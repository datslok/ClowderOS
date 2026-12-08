// The vector registers at a switch (sched/thread.h), Linux's switch_fpu: a user thread leaving a core has its
// registers saved and is marked to load them on its way back to user mode; not again while still marked (it never got
// back to user mode, so its area holds them), never for a kernel thread, which has none, nor for a dying one (Linux's
// fpu__drop). The segment registers too: saved as a user thread leaves, loaded as one arrives.
#include "arch/preempt.h"
#include "fake_core.h"
#include "sched/thread.h"
#include "test.h"

static struct FakeCore core;
static alignas(64) unsigned char area[512];

static void yieldOnce(void *argument) {
    (void)argument;
    threadYield();
}

static void justExit(void *argument) {
    (void)argument;
}

// The thread with fpu, and a kernel thread that yields once beside it, so the thread's own yield switches to another
// (a thread alone yielding keeps the core: EEVDF picks it again).
static struct Thread *start(ThreadFunction *function, struct FpuState fpu) {
    fakeCoreStart(&core, 2'100'000, 1'000'000'000);
    struct Thread *thread = threadMake(&core.queue, function, nullptr, "fpu");
    struct Thread *other = threadMake(&core.queue, yieldOnce, nullptr, "other");
    REQUIRE(thread != nullptr && other != nullptr);
    thread->fpu = fpu;
    threadGet(thread);
    preemptDisable();
    runQueueAdd(&core.queue, thread);
    runQueueAdd(&core.queue, other);
    preemptEnableNoResched();
    return thread;
}

static void runUntilAllExit(void) {
    for (unsigned turn = 0; turn < 10 && !runQueueOnlyIdle(&core.queue); turn++) {
        threadYield();
    }
}

// Back in user mode once (nothing to load), it yields to the other thread: saved here once, marked, its core noted;
// its exit saves nothing.
TEST(aUserThreadsRegistersAreSavedWhenItLeavesTheCore) {
    struct Thread *thread = start(yieldOnce, (struct FpuState){.area = area, .lastCore = 7, .needLoad = false});
    runUntilAllExit();
    CHECK_EQUAL(core.fpuSaves, 1u);
    CHECK_EQUAL(core.fpuSavedLast, thread);
    CHECK(thread->fpu.needLoad);
    CHECK_EQUAL(thread->fpu.lastCore, core.queue.number);
    threadPut(thread);
}

// Switched out again before reaching user mode: its area already holds its registers.
TEST(aThreadStillToLoadIsNotSavedAgain) {
    struct Thread *thread = start(yieldOnce, (struct FpuState){.area = area, .lastCore = 7, .needLoad = true});
    runUntilAllExit();
    CHECK_EQUAL(core.fpuSaves, 0u);
    CHECK_EQUAL(thread->fpu.lastCore, 7u);
    threadPut(thread);
}

TEST(aKernelThreadSavesNothing) {
    struct Thread *thread = start(yieldOnce, (struct FpuState){});
    runUntilAllExit();
    CHECK_EQUAL(core.fpuSaves, 0u);
    threadPut(thread);
}

// It runs twice, around its one yield to a kernel thread, so two loads and one save; its exit saves nothing.
TEST(aUserThreadsSegmentsAreSavedAsItLeavesAndLoadedAsItArrives) {
    struct Thread *thread = start(yieldOnce, (struct FpuState){.area = area, .lastCore = 7, .needLoad = true});
    runUntilAllExit();
    CHECK_EQUAL(core.segmentSaves, 1u);
    CHECK_EQUAL(core.segmentsSavedLast, thread);
    CHECK_EQUAL(core.segmentLoads, 2u);
    CHECK_EQUAL(core.segmentsLoadedLast, thread);
    threadPut(thread);
}

TEST(kernelThreadsLeaveTheSegmentsAlone) {
    struct Thread *thread = start(yieldOnce, (struct FpuState){});
    runUntilAllExit();
    CHECK_EQUAL(core.segmentSaves, 0u);
    CHECK_EQUAL(core.segmentLoads, 0u);
    threadPut(thread);
}

// Linux's fpu__drop: a thread's exit leaves its registers unsaved, its area about to go.
TEST(anExitingThreadIsNotSaved) {
    struct Thread *thread = start(justExit, (struct FpuState){.area = area, .lastCore = 7, .needLoad = false});
    runUntilAllExit();
    CHECK_EQUAL(core.fpuSaves, 0u);
    threadPut(thread);
}
