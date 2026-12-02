// The buddy with many cores at once (mm/buddy.h), on real Windows threads standing in for them: each core with its
// cache, the shared lists under their lock, a cache drained by another core under the cache's own lock.
#include "arch/spinlock.h"
#include "mm/buddy.h"
#include "test.h"
#include "thread_helpers.h"

#include <string.h>

static constexpr unsigned CORES = 8;
static constexpr uint64_t MIB = 1024 * 1024;
// RAM from 4 MiB to 8 MiB: 1024 pages, fewer than the cores can hold at once, so they run out now and then and
// drain one another's caches.
static constexpr uint64_t RAM_BASE = 4 * MIB;
static constexpr uint64_t RAM_END = 8 * MIB;
static constexpr uint64_t ARRAY_PAGES = RAM_END / PAGE_SIZE;

static struct Page pages[ARRAY_PAGES];
static struct Buddy buddy;
static struct BuddyCache caches[CORES];
static struct SpinNodes nodes[CORES];
static thread_local unsigned threadCore;

static unsigned currentCore(void) {
    return threadCore;
}

static unsigned buddyCore(void *) {
    return threadCore;
}

static unsigned badFrees;

static void countBadFree(void *, uint64_t, unsigned, enum BuddyBadFree) {
    __atomic_add_fetch(&badFrees, 1, __ATOMIC_RELAXED);
}

static void start(void) {
    spinLockUseCores(&(struct SpinCores){.nodes = nodes, .count = CORES, .thisCore = currentCore});
    memset(pages, 0, sizeof(pages));
    memset(caches, 0, sizeof(caches));
    const struct BootMemoryRegion regions[] = {
        {.base = RAM_BASE, .length = RAM_END - RAM_BASE, .type = BOOT_MEMORY_USABLE}};
    pageArrayInit(pages, regions, 1);
    const struct BuddySetup setup = {.pages = pages,
                                     .records = pageArrayRecords(regions, 1),
                                     .badFree = countBadFree,
                                     .caches = caches,
                                     .cacheCount = CORES,
                                     .core = buddyCore,
                                     .cacheBatch = 15,
                                     .cacheHigh = 60};
    buddyInit(&buddy, &setup);
    buddyAdd(&buddy, RAM_BASE, RAM_END);
    badFrees = 0;
}

// Which core holds each page: a page handed to two cores at once shows as an overlap.
static unsigned holder[ARRAY_PAGES];
static unsigned overlaps;

static void hold(uint64_t physical, unsigned order, unsigned core) {
    for (uint64_t page = physical / PAGE_SIZE; page < physical / PAGE_SIZE + (1ull << order); page++) {
        unsigned none = 0;
        if (!__atomic_compare_exchange_n(&holder[page], &none, core + 1, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
            __atomic_add_fetch(&overlaps, 1, __ATOMIC_RELAXED);
        }
    }
}

static void letGo(uint64_t physical, unsigned order) {
    for (uint64_t page = physical / PAGE_SIZE; page < physical / PAGE_SIZE + (1ull << order); page++) {
        __atomic_store_n(&holder[page], 0, __ATOMIC_RELAXED);
    }
}

// A fixed sequence a core (xorshift), so a run is the same from one to the next but for the threads' timing.
static uint32_t nextRandom(uint32_t *state) {
    *state ^= *state << 13;
    *state ^= *state >> 17;
    *state ^= *state << 5;
    return *state;
}

static constexpr unsigned STEPS_A_CORE = 20'000;
static constexpr unsigned HELD_MOST = 32;

// Allocates and frees blocks of orders 0-4 at random, up to 32 held, then frees what it holds.
static void churn(void *argument) {
    threadCore = (unsigned)(uintptr_t)argument;
    uint32_t state = 0x9e3779b9u * (threadCore + 1);
    uint64_t held[HELD_MOST];
    unsigned orders[HELD_MOST];
    unsigned count = 0;
    for (unsigned step = 0; step < STEPS_A_CORE; step++) {
        uint32_t choice = nextRandom(&state);
        if (count == HELD_MOST || (count != 0 && choice % 2 == 0)) {
            unsigned index = (choice >> 8) % count;
            letGo(held[index], orders[index]);
            buddyFree(&buddy, held[index], orders[index]);
            count--;
            held[index] = held[count];
            orders[index] = orders[count];
            continue;
        }
        unsigned order = (choice >> 8) % 5;
        uint64_t physical = 0;
        if (buddyAllocate(&buddy, order, 0, &physical) == 0) {
            hold(physical, order, threadCore);
            held[count] = physical;
            orders[count] = order;
            count++;
        }
    }
    for (unsigned index = 0; index < count; index++) {
        letGo(held[index], orders[index]);
        buddyFree(&buddy, held[index], orders[index]);
    }
}

// No page is ever held by two cores, no good free is refused, and every page comes back.
TEST(theBuddyHandsEachPageToOneCoreAtATime) {
    start();
    memset(holder, 0, sizeof(holder));
    overlaps = 0;
    struct TestThread *threads[CORES];
    for (unsigned core = 0; core < CORES; core++) {
        REQUIRE((threads[core] = testThreadStart(churn, (void *)(uintptr_t)core)) != nullptr);
    }
    for (unsigned core = 0; core < CORES; core++) {
        REQUIRE(testThreadJoin(threads[core]));
    }
    CHECK_EQUAL(overlaps, 0u);
    CHECK_EQUAL(badFrees, 0u);
    CHECK_EQUAL(buddyFreePages(&buddy), (RAM_END - RAM_BASE) / PAGE_SIZE);
    CHECK_EQUAL(buddy.lock.value, 0u);
}

// Two cores freeing the same page at once: one free is taken, the other refused as a double free.
static uint64_t contested;
static unsigned arrived;
static unsigned round;

static void freeContested(void *argument) {
    threadCore = (unsigned)(uintptr_t)argument;
    for (unsigned turn = 1; turn <= 200; turn++) {
        while (__atomic_load_n(&round, __ATOMIC_ACQUIRE) != turn) {
        }
        buddyFree(&buddy, contested, 0);
        __atomic_add_fetch(&arrived, 1, __ATOMIC_RELEASE);
    }
}

TEST(twoCoresFreeingOnePageAtOnceAreCaughtAsADoubleFree) {
    start();
    round = 0;
    struct TestThread *threads[2];
    for (unsigned index = 0; index < 2; index++) {
        REQUIRE((threads[index] = testThreadStart(freeContested, (void *)(uintptr_t)(index + 1))) != nullptr);
    }
    for (unsigned turn = 1; turn <= 200; turn++) {
        REQUIRE_EQUAL(buddyAllocate(&buddy, 0, 0, &contested), 0);
        arrived = 0;
        __atomic_store_n(&round, turn, __ATOMIC_RELEASE);
        TEST_WAIT_FOR(__atomic_load_n(&arrived, __ATOMIC_ACQUIRE) == 2);
        REQUIRE_EQUAL(badFrees, turn);
    }
    REQUIRE(testThreadJoin(threads[0]));
    REQUIRE(testThreadJoin(threads[1]));
}
