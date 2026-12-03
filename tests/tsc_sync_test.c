// Linux's TSC warp test (smp/tsc_sync.h): both halves on real Windows threads standing in for cores, reading a shared
// counter as the TSC, the new core's reads moved by a planted offset.
#include "log/log.h"
#include "log_helpers.h"
#include "smp/tsc_sync.h"
#include "test.h"
#include "thread_helpers.h"

#include <string.h>

static constexpr unsigned CORES = 2;
static struct SpinNodes nodes[CORES];
static thread_local unsigned threadCore;

static unsigned currentCore(void) {
    return threadCore;
}

// The TSC both cores read: one counter, so neither ever runs ahead of time by itself.
static uint64_t counter;

// A core's view of it: offset added (a core behind has a negative one); flip makes every other read go the other way,
// a TSC that warps back and forth.
struct View {
    int64_t offset;
    bool flip;
    unsigned reads;
};

static uint64_t readView(void *context) {
    struct View *view = context;
    uint64_t now = __atomic_add_fetch(&counter, 1, __ATOMIC_RELAXED) + (1ull << 40);
    bool turn = view->flip && (view->reads++ & 1) != 0;
    return now + (uint64_t)(turn ? -view->offset : view->offset);
}

static struct TscWarpTest test;
static struct View views[CORES];
static uint64_t warps[CORES];
static struct TestThread *threads[CORES];
// Reads of the counter a run lasts: enough for the two threads to take turns many times.
static constexpr uint64_t RUN_CYCLES = 200'000;

static void half(void *argument) {
    unsigned core = (unsigned)(uintptr_t)argument;
    threadCore = core;
    warps[core] = tscWarpRun(&test, readView, &views[core], RUN_CYCLES);
}

// A run with the new core (1) seeing the TSC moved by offset; both warps in warps[].
static void run(int64_t offset, bool flip) {
    spinLockUseCores(&(struct SpinCores){.nodes = nodes, .count = CORES, .thisCore = currentCore});
    test = (struct TscWarpTest){};
    views[0] = (struct View){};
    views[1] = (struct View){.offset = offset, .flip = flip};
    for (unsigned core = 0; core < CORES; core++) {
        threads[core] = testThreadStart(half, (void *)(uintptr_t)core);
        REQUIRE(threads[core] != nullptr);
    }
    for (unsigned core = 0; core < CORES; core++) {
        REQUIRE(testThreadJoin(threads[core]));
    }
}

TEST(aTscBothCoresShareHasNoWarp) {
    run(0, false);
    CHECK_EQUAL(test.warps, 0u);
    CHECK_EQUAL(warps[0], 0ull);
    CHECK_EQUAL(warps[1], 0ull);
    CHECK_EQUAL(tscSyncJudge(&test, warps[1], TSC_SYNC_TRIES).outcome, TSC_SYNC_PASSED);
}

// A new core 5000 behind sees the other's last read above its own: it moves forward by what it saw.
TEST(aCoreBehindMovesForwardByItsWarp) {
    run(-5000, false);
    CHECK(test.warps > 0);
    CHECK(warps[1] > 4000 && warps[1] <= 5000);
    CHECK_EQUAL(warps[0], 0ull);
    struct TscSyncVerdict verdict = tscSyncJudge(&test, warps[1], TSC_SYNC_TRIES);
    CHECK_EQUAL(verdict.outcome, TSC_SYNC_AGAIN);
    CHECK_EQUAL(verdict.adjustBy, (int64_t)warps[1]);
}

// A new core 5000 ahead sees nothing; the other does, and the new core moves back by it.
TEST(aCoreAheadMovesBackByTheOthersWarp) {
    run(5000, false);
    CHECK_EQUAL(warps[1], 0ull);
    CHECK(warps[0] > 4000 && warps[0] <= 5000);
    CHECK(!test.randomWarps);
    struct TscSyncVerdict verdict = tscSyncJudge(&test, warps[1], TSC_SYNC_TRIES);
    CHECK_EQUAL(verdict.outcome, TSC_SYNC_AGAIN);
    CHECK_EQUAL(verdict.adjustBy, -(int64_t)test.maxWarp);
}

// A TSC going back and forth is seen by both cores in turn: Linux's random warps, no use moving it.
TEST(warpsBackAndForthAreRandom) {
    run(5000, true);
    CHECK(test.randomWarps);
    CHECK_EQUAL(tscSyncJudge(&test, warps[1], TSC_SYNC_TRIES).outcome, TSC_SYNC_FAILED);
}

// The last try with a warp fails; without TSC_ADJUST the first is the last.
TEST(aWarpOnTheLastTryFails) {
    struct TscWarpTest seen = {.maxWarp = 300, .warps = 2};
    CHECK_EQUAL(tscSyncJudge(&seen, 300, 2).outcome, TSC_SYNC_AGAIN);
    CHECK_EQUAL(tscSyncJudge(&seen, 300, 1).outcome, TSC_SYNC_FAILED);
}

static uint32_t packageList[8];
static size_t referenceList[8];

static struct TscSyncPackages fresh(void) {
    return (struct TscSyncPackages){.packages = packageList, .references = referenceList, .capacity = 8};
}

// With TSC_ADJUST, the boot core's package copies its value and runs nothing; a new package's first core runs 20 ms,
// and once it passed, its package copies from it.
TEST(withTscAdjustAPackagesFirstCoreAloneRuns) {
    struct TscSyncPackages passed = fresh();
    tscSyncPassed(&passed, 0, 0);
    struct TscSyncChoice sibling = tscSyncChoose(&passed, 0, true, false);
    CHECK_EQUAL(sibling.step, TSC_SYNC_COPY);
    CHECK_EQUAL(sibling.reference, (size_t)0);
    struct TscSyncChoice first = tscSyncChoose(&passed, 1, true, false);
    CHECK_EQUAL(first.step, TSC_SYNC_TEST);
    CHECK_EQUAL(first.ms, TSC_SYNC_MS);
    tscSyncPassed(&passed, 1, 2);
    struct TscSyncChoice second = tscSyncChoose(&passed, 1, true, false);
    CHECK_EQUAL(second.step, TSC_SYNC_COPY);
    CHECK_EQUAL(second.reference, (size_t)2);
}

// Without it every core runs: 2 ms beside a core of its package already running, 20 ms in a package of its own.
TEST(withoutTscAdjustEveryCoreRuns) {
    struct TscSyncPackages passed = fresh();
    tscSyncPassed(&passed, 0, 0);
    struct TscSyncChoice sibling = tscSyncChoose(&passed, 0, false, false);
    CHECK_EQUAL(sibling.step, TSC_SYNC_TEST);
    CHECK_EQUAL(sibling.ms, TSC_SYNC_SIBLING_MS);
    CHECK_EQUAL(tscSyncChoose(&passed, 3, false, false).ms, TSC_SYNC_MS);
}

// tsc=reliable runs nothing, but a copy still keeps a package's cores alike.
TEST(reliableRunsNothingButStillCopies) {
    struct TscSyncPackages passed = fresh();
    tscSyncPassed(&passed, 0, 0);
    CHECK_EQUAL(tscSyncChoose(&passed, 0, true, true).step, TSC_SYNC_COPY);
    CHECK_EQUAL(tscSyncChoose(&passed, 1, true, true).step, TSC_SYNC_NONE);
    CHECK_EQUAL(tscSyncChoose(&passed, 0, false, true).step, TSC_SYNC_NONE);
}

// A package's reference is its first core passed; a later one does not replace it.
TEST(aPackagesFirstPassedCoreStaysItsReference) {
    struct TscSyncPackages passed = fresh();
    tscSyncPassed(&passed, 4, 1);
    tscSyncPassed(&passed, 4, 3);
    CHECK_EQUAL(passed.count, (size_t)1);
    CHECK_EQUAL(tscSyncChoose(&passed, 4, true, false).reference, (size_t)1);
}

static struct Collected collected;
static struct LogConsole console;
static int64_t msrValue;
static unsigned restores;

static int64_t readMsr(void) {
    return msrValue;
}

static void writeMsr(int64_t value) {
    msrValue = value;
    restores++;
}

static struct Log *startLog(void) {
    logRemoveConsole(&kernelLog, &console);
    collected = (struct Collected){0};
    collectFromNow(&kernelLog, &console, &collected);
    return &kernelLog;
}

// Firmware moving TSC_ADJUST behind the kernel's back: put back, with Linux's line once; not looked at again within
// the second.
TEST(aChangedTscAdjustIsRestoredAtMostOnceASecond) {
    struct Log *log = startLog();
    struct TscAdjustKeep keep = {.adjusted = 40};
    msrValue = 40;
    restores = 0;
    CHECK(!tscAdjustVerify(&keep, 2, 1'000, readMsr, writeMsr, log));
    msrValue = -7;
    CHECK(!tscAdjustVerify(&keep, 2, 500'000'000, readMsr, writeMsr, log));
    CHECK(tscAdjustVerify(&keep, 2, 1'000'001'000, readMsr, writeMsr, log));
    CHECK_EQUAL(msrValue, (int64_t)40);
    CHECK(strstr(collected.text, "[Firmware Bug]: TSC ADJUST differs: CPU2 -7 --> 40. Restoring\n") != nullptr);
    msrValue = 9;
    collected = (struct Collected){0};
    CHECK(tscAdjustVerify(&keep, 2, 3'000'000'000, readMsr, writeMsr, log));
    CHECK_EQUAL(restores, 2u);
    CHECK(strstr(collected.text, "Restoring") == nullptr);
}
