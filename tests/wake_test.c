// Sleeping and waking on one core (sched/thread.h), run for real on Windows as thread_test.c's threads: a sleep taken
// only when unwoken, a wake between the state and the sleep kept, a preemption there not taken for a sleep, a delayed
// sleeper put back, the state a wake needs, onCore, and a woken thread with a shorter slice preempting its waker.
#include "arch/preempt.h"
#include "fake_core.h"
#include "sched/thread.h"
#include "test.h"

static struct FakeCore core;
static const uint64_t BASE_SLICE = 2'100'000;
static const uint64_t START_NS = 1'000'000'000;
static constexpr uint64_t MS = 1'000'000;

static constexpr size_t STEPS_MOST = 16;
static int steps[STEPS_MOST];
static size_t stepCount;
static bool condition;

static void setUp(void) {
    fakeCoreStart(&core, BASE_SLICE, START_NS);
    stepCount = 0;
    condition = false;
}

static void record(int value) {
    if (stepCount < STEPS_MOST) {
        steps[stepCount++] = value;
    }
}

static void runUntilAllExit(void) {
    for (unsigned turn = 0; turn < 100 && !runQueueOnlyIdle(&core.queue); turn++) {
        runQueueYield(&core.queue);
    }
}

// The sleep's loop as Linux writes it: the state, then the test, then the sleep.
static void sleepUntilCondition(unsigned state) {
    for (;;) {
        threadSetState(currentThread(), state);
        if (__atomic_load_n(&condition, __ATOMIC_RELAXED)) {
            break;
        }
        threadSchedule();
    }
    threadSetState(currentThread(), THREAD_RUNNING);
}

static bool onCoreInThread;

static void sleeper(void *) {
    onCoreInThread = currentThread()->onCore;
    record(1);
    sleepUntilCondition(THREAD_UNINTERRUPTIBLE);
    record(2);
}

static struct Thread *startSleeper(ThreadFunction *function) {
    struct Thread *thread = threadMake(&core.queue, function, nullptr, "sleeper");
    REQUIRE(thread != nullptr);
    runQueueAdd(&core.queue, thread);
    return thread;
}

TEST(aSleepingThreadRunsAgainOnlyOnceWoken) {
    setUp();
    struct Thread *thread = startSleeper(sleeper);
    CHECK_EQUAL(stepCount, 1);
    CHECK(onCoreInThread);
    CHECK_EQUAL(thread->state, THREAD_UNINTERRUPTIBLE);
    CHECK(!thread->fair.onQueue);
    CHECK(!thread->onCore);
    CHECK(core.idle.onCore);
    CHECK(runQueueOnlyIdle(&core.queue));
    runQueueYield(&core.queue);
    CHECK_EQUAL(stepCount, 1);
    condition = true;
    // The idle thread gives way at once: the thread runs to its end before the wake returns.
    CHECK(threadWakeUp(thread, THREAD_NORMAL));
    CHECK_EQUAL(stepCount, 2);
    CHECK(runQueueOnlyIdle(&core.queue));
    CHECK_EQUAL(core.queue.wakes.local, 1);
}

static bool wokeItself;

// An interrupt's wake of the running thread, between its state and its sleep: the sleep is not taken.
static void wokenBeforeSleeping(void *) {
    threadSetState(currentThread(), THREAD_UNINTERRUPTIBLE);
    wokeItself = threadWakeUp(currentThread(), THREAD_NORMAL);
    threadSchedule();
    record(1);
}

TEST(aWakeBetweenTheStateAndTheSleepIsNotLost) {
    setUp();
    wokeItself = false;
    startSleeper(wokenBeforeSleeping);
    CHECK(wokeItself);
    CHECK_EQUAL(stepCount, 1);
    CHECK(runQueueOnlyIdle(&core.queue));
}

// Preempted by the slice's timer after setting its state: still queued, it runs again unwoken.
static void preemptedAfterTheState(void *) {
    threadSetState(currentThread(), THREAD_UNINTERRUPTIBLE);
    core.nowNs += BASE_SLICE;
    fakeCoreTimerInterrupt();
    record(1);
    threadSetState(currentThread(), THREAD_RUNNING);
}

static void recordTwo(void *) {
    record(2);
}

TEST(aPreemptionAfterTheStateIsNotASleep) {
    setUp();
    struct Thread *threads[2] = {
        threadMake(&core.queue, preemptedAfterTheState, nullptr, "preempted"),
        threadMake(&core.queue, recordTwo, nullptr, "other"),
    };
    preemptDisable();
    runQueueAdd(&core.queue, threads[0]);
    runQueueAdd(&core.queue, threads[1]);
    preemptEnableNoResched();
    runUntilAllExit();
    REQUIRE_EQUAL(stepCount, 2);
    CHECK_EQUAL(steps[0], 2);
    CHECK_EQUAL(steps[1], 1);
}

TEST(aWakeForOtherStatesLeavesTheSleeperAsleep) {
    setUp();
    struct Thread *thread = startSleeper(sleeper);
    CHECK(!threadWakeUp(thread, THREAD_INTERRUPTIBLE));
    CHECK_EQUAL(thread->state, THREAD_UNINTERRUPTIBLE);
    CHECK_EQUAL(stepCount, 1);
    condition = true;
    CHECK(threadWakeUp(thread, THREAD_NORMAL));
    // A running thread is not woken again.
    CHECK_EQUAL(stepCount, 2);
}

TEST(aNewThreadIsNotWokenByAWake) {
    setUp();
    struct Thread *thread = threadMake(&core.queue, recordTwo, nullptr, "new");
    REQUIRE(thread != nullptr);
    CHECK(!threadWakeUp(thread, THREAD_NORMAL));
    CHECK_EQUAL(stepCount, 0);
    runQueueAdd(&core.queue, thread);
    CHECK_EQUAL(stepCount, 1);
}

static struct Thread *delayed;
static bool delayedSeen;
static bool queuedAfterWake;
static uint64_t vruntimeBefore;
static uint64_t vruntimeAfter;

// Runs ahead of the other, then sleeps owing time: kept queued, delayed.
static void sleepOwing(void *) {
    core.nowNs += 1 * MS;
    threadSetState(currentThread(), THREAD_UNINTERRUPTIBLE);
    if (!__atomic_load_n(&condition, __ATOMIC_RELAXED)) {
        threadSchedule();
    }
    threadSetState(currentThread(), THREAD_RUNNING);
    record(1);
}

static void wakeDelayed(void *) {
    delayedSeen = delayed->fair.delayed && delayed->fair.onQueue;
    vruntimeBefore = delayed->fair.vruntime;
    condition = true;
    CHECK(threadWakeUp(delayed, THREAD_NORMAL));
    queuedAfterWake = delayed->fair.onQueue && !delayed->fair.delayed && delayed->state == THREAD_RUNNING;
    vruntimeAfter = delayed->fair.vruntime;
    record(2);
}

TEST(aDelayedSleeperWokenTakesItsPlaceAgain) {
    setUp();
    delayed = threadMake(&core.queue, sleepOwing, nullptr, "owing");
    struct Thread *waker = threadMake(&core.queue, wakeDelayed, nullptr, "waker");
    preemptDisable();
    runQueueAdd(&core.queue, delayed);
    runQueueAdd(&core.queue, waker);
    preemptEnableNoResched();
    runUntilAllExit();
    CHECK(delayedSeen);
    CHECK(queuedAfterWake);
    CHECK_EQUAL(vruntimeAfter, vruntimeBefore);
    REQUIRE_EQUAL(stepCount, 2);
    CHECK_EQUAL(steps[0], 2);
    CHECK_EQUAL(steps[1], 1);
}

static struct Thread *shortSleeper;

static void wakeShortSleeper(void *) {
    condition = true;
    threadWakeUp(shortSleeper, THREAD_NORMAL);
    record(1);
}

// PREEMPT_SHORT on one core: the woken thread runs before its waker's wake returns.
TEST(aWokenThreadWithAShorterSlicePreemptsItsWaker) {
    setUp();
    shortSleeper = threadMake(&core.queue, sleeper, nullptr, "short");
    REQUIRE(shortSleeper != nullptr);
    fairEntitySetSlice(&shortSleeper->fair, SLICE_MIN_NS);
    runQueueAdd(&core.queue, shortSleeper);
    REQUIRE_EQUAL(stepCount, 1);
    stepCount = 0;
    startSleeper(wakeShortSleeper);
    runUntilAllExit();
    REQUIRE_EQUAL(stepCount, 2);
    CHECK_EQUAL(steps[0], 2);
    CHECK_EQUAL(steps[1], 1);
}
