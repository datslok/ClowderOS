// The vmalloc area with many cores at once (mm/vmalloc_area.h), on real Windows threads standing in for them: its tree
// under its lock, a range claimed by one core only.
#include "arch/paging.h"
#include "arch/spinlock.h"
#include "mm/layout.h"
#include "mm/vmalloc_area.h"
#include "test.h"
#include "thread_helpers.h"

#include <stdlib.h>

static constexpr unsigned CORES = 8;
static constexpr uint64_t PAGES = 4096;

static struct SpinNodes nodes[CORES];
static thread_local unsigned threadCore;

static unsigned currentCore(void) {
    return threadCore;
}

static struct VmallocArea area;
static unsigned badFrees;

// Windows' heap takes its own lock, so records can come from any thread.
static struct VmallocRange *allocateRecord(void *) {
    return malloc(sizeof(struct VmallocRange));
}

static void freeRecord(void *, struct VmallocRange *record) {
    free(record);
}

static void countBadFree(void *, uint64_t) {
    __atomic_add_fetch(&badFrees, 1, __ATOMIC_RELAXED);
}

static void start(void) {
    spinLockUseCores(&(struct SpinCores){.nodes = nodes, .count = CORES, .thisCore = currentCore});
    badFrees = 0;
    const struct VmallocSetup setup = {.start = VMALLOC_FIXED_START,
                                       .size = PAGES * PAGE_SIZE,
                                       .allocateRecord = allocateRecord,
                                       .freeRecord = freeRecord,
                                       .badFree = countBadFree};
    REQUIRE_EQUAL(vmallocAreaInit(&area, &setup), 0);
}

// Which core holds each page of the area: a page handed to two at once shows as an overlap.
static unsigned holder[PAGES];
static unsigned overlaps;

static void hold(uint64_t start, uint64_t pages, unsigned value, unsigned expected) {
    uint64_t first = (start - VMALLOC_FIXED_START) / PAGE_SIZE;
    for (uint64_t page = first; page < first + pages; page++) {
        unsigned seen = expected;
        if (!__atomic_compare_exchange_n(&holder[page], &seen, value, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
            __atomic_add_fetch(&overlaps, 1, __ATOMIC_RELAXED);
        }
    }
}

static uint32_t nextRandom(uint32_t *state) {
    *state ^= *state << 13;
    *state ^= *state >> 17;
    *state ^= *state << 5;
    return *state;
}

static constexpr unsigned STEPS_A_CORE = 20'000;
static constexpr unsigned HELD_MOST = 16;

static void churn(void *argument) {
    threadCore = (unsigned)(uintptr_t)argument;
    uint32_t state = 0x9e3779b9u * (threadCore + 1);
    uint64_t starts[HELD_MOST];
    uint64_t sizes[HELD_MOST];
    unsigned count = 0;
    for (unsigned step = 0; step < STEPS_A_CORE; step++) {
        uint32_t choice = nextRandom(&state);
        if (count == HELD_MOST || (count != 0 && choice % 2 == 0)) {
            unsigned index = (choice >> 8) % count;
            hold(starts[index], sizes[index] / PAGE_SIZE + 1, 0, threadCore + 1);
            vmallocAreaRelease(&area, starts[index]);
            count--;
            starts[index] = starts[count];
            sizes[index] = sizes[count];
            continue;
        }
        uint64_t size = ((choice >> 8) % 8 + 1) * PAGE_SIZE;
        uint64_t start = 0;
        if (vmallocAreaReserve(&area, size, PAGE_SIZE, 0, &start) == 0) {
            hold(start, size / PAGE_SIZE + 1, threadCore + 1, 0);
            starts[count] = start;
            sizes[count] = size;
            count++;
        }
    }
    while (count > 0) {
        count--;
        hold(starts[count], sizes[count] / PAGE_SIZE + 1, 0, threadCore + 1);
        vmallocAreaRelease(&area, starts[count]);
    }
}

// No page, guard pages included, is handed to two cores at once, and the whole area is free again after.
TEST(theVmallocAreaHandsEachRangeToOneCore) {
    start();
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
    CHECK_EQUAL(area.freeBytes, PAGES * PAGE_SIZE);
    CHECK_EQUAL(area.busyRanges, 0u);
}

// Two cores claiming one range at once, as two vfrees of one buffer: one gets it, the other nothing.
static uint64_t contested;
static unsigned arrived;
static unsigned round;
static unsigned claims;

static void claimContested(void *argument) {
    threadCore = (unsigned)(uintptr_t)argument;
    for (unsigned turn = 1; turn <= 200; turn++) {
        while (__atomic_load_n(&round, __ATOMIC_ACQUIRE) != turn) {
        }
        if (vmallocAreaClaim(&area, contested, VMALLOC_USE_PAGES) != nullptr) {
            __atomic_add_fetch(&claims, 1, __ATOMIC_RELAXED);
        }
        __atomic_add_fetch(&arrived, 1, __ATOMIC_RELEASE);
    }
}

TEST(twoCoresClaimingOneRangeAtOnceGetItOnce) {
    start();
    round = 0;
    claims = 0;
    struct TestThread *threads[2];
    for (unsigned index = 0; index < 2; index++) {
        REQUIRE((threads[index] = testThreadStart(claimContested, (void *)(uintptr_t)(index + 1))) != nullptr);
    }
    for (unsigned turn = 1; turn <= 200; turn++) {
        REQUIRE_EQUAL(vmallocAreaReserve(&area, PAGE_SIZE, PAGE_SIZE, 0, &contested), 0);
        vmallocAreaSetUse(&area, contested, VMALLOC_USE_PAGES, nullptr);
        arrived = 0;
        __atomic_store_n(&round, turn, __ATOMIC_RELEASE);
        TEST_WAIT_FOR(__atomic_load_n(&arrived, __ATOMIC_ACQUIRE) == 2);
        REQUIRE_EQUAL(claims, turn);
        vmallocAreaRelease(&area, contested);
    }
    REQUIRE(testThreadJoin(threads[0]));
    REQUIRE(testThreadJoin(threads[1]));
    CHECK_EQUAL(badFrees, 0u);
}
