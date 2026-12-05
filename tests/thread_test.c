// Threads on one core (sched/thread.h), run for real on Windows: the test is the core's idle thread, the others run on
// heap stacks through the real switch, picked by EEVDF on a fake clock, yielding, exiting and preempted by a fake
// slice timer whose "interrupt" a spinning thread raises itself once the clock passes its deadline.
#include "arch/interrupt_flag.h"
#include "arch/preempt.h"
#include "fake_core.h"
#include "sched/thread.h"
#include "test.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

static struct FakeCore core;
// Linux's base slice on 4 cores: 2.1 ms.
static const uint64_t BASE_SLICE = 2'100'000;
static const uint64_t START_NS = 1'000'000'000;

static void setUp(void) {
    fakeCoreStart(&core, BASE_SLICE, START_NS);
}

// The idle thread yields until every other thread has exited.
static void runUntilAllExit(void) {
    for (unsigned turn = 0; turn < 100 && !runQueueOnlyIdle(&core.queue); turn++) {
        threadYield();
    }
}

// Several added while preemption is held off, as the boot adds them with interrupts off: none runs until the idle
// thread yields.
static void addHeld(struct Thread **threads, size_t count) {
    preemptDisable();
    for (size_t index = 0; index < count; index++) {
        runQueueAdd(&core.queue, threads[index]);
    }
    preemptEnableNoResched();
}

// What the threads did, in order.
static constexpr size_t STEPS_MOST = 64;
static int steps[STEPS_MOST];
static size_t stepCount;
static bool interruptsOnInThread;
static uint64_t countInThread;

static void record(int value) {
    if (stepCount < STEPS_MOST) {
        steps[stepCount++] = value;
    }
}

// Records its tag, yields, records it again: two turns.
static void twoTurns(void *argument) {
    int tag = *(int *)argument;
    interruptsOnInThread = fakeInterruptsOn;
    countInThread = preemptCountValue();
    record(tag);
    threadYield();
    record(tag);
}

static struct Thread *make(int *tag) {
    return threadMake(&core.queue, twoTurns, tag, "two-turns");
}

TEST(threadsYieldingTakeTurnsInTheOrderTheyWereAdded) {
    setUp();
    stepCount = 0;
    int tags[3] = {1, 2, 3};
    struct Thread *threads[3];
    for (int index = 0; index < 3; index++) {
        threads[index] = make(&tags[index]);
        REQUIRE(threads[index] != nullptr);
    }
    addHeld(threads, 3);
    runUntilAllExit();
    int expected[] = {1, 2, 3, 1, 2, 3};
    REQUIRE_EQUAL(stepCount, 6);
    for (size_t index = 0; index < 6; index++) {
        CHECK_EQUAL(steps[index], expected[index]);
    }
    CHECK_EQUAL(core.queue.current, &core.idle);
    CHECK_EQUAL(core.queue.fair.queued, 0);
}

TEST(aThreadAddedWhileTheIdleThreadRunsPreemptsItAtOnce) {
    setUp();
    stepCount = 0;
    int tag = 1;
    runQueueAdd(&core.queue, make(&tag));
    // It ran before the add returned, through its yield (nothing else queued) to its end.
    CHECK_EQUAL(stepCount, 2);
    CHECK(runQueueOnlyIdle(&core.queue));
    CHECK(!needResched());
}

TEST(aSwitchWantedWithInterruptsOffWaitsForThemAndTheNextChance) {
    setUp();
    stepCount = 0;
    int tag = 1;
    fakeInterruptsOn = false;
    runQueueAdd(&core.queue, make(&tag));
    CHECK_EQUAL(stepCount, 0);
    CHECK(needResched());
    cpuInterruptsOn();
    preemptDisable();
    preemptEnable();
    CHECK_EQUAL(stepCount, 2);
    CHECK(runQueueOnlyIdle(&core.queue));
}

TEST(aNewThreadRunsWithInterruptsOnAndNothingHoldingPreemptionOff) {
    setUp();
    int tag = 1;
    struct Thread *thread = make(&tag);
    addHeld(&thread, 1);
    interruptsOnInThread = false;
    countInThread = UINT64_MAX;
    runUntilAllExit();
    CHECK(interruptsOnInThread);
    CHECK_EQUAL(countInThread, 0);
    CHECK_EQUAL(preemptCountRead(), PREEMPT_ENABLED);
}

TEST(theQueueIsToldOfEachThreadOnceItRuns) {
    setUp();
    int tag = 1;
    struct Thread *thread = make(&tag);
    addHeld(&thread, 1);
    threadYield();
    // The thread ran once and yielded back: told of it, then of the idle thread.
    CHECK_EQUAL(core.runningCount, 2);
    CHECK_EQUAL(core.runningLast, &core.idle);
    runUntilAllExit();
}

TEST(yieldingWithNothingElseQueuedKeepsRunning) {
    setUp();
    threadYield();
    CHECK_EQUAL(core.queue.current, &core.idle);
    CHECK_EQUAL(core.runningCount, 0);
    CHECK(fakeInterruptsOn);
    CHECK_EQUAL(preemptCountRead(), PREEMPT_ENABLED);
}

TEST(anExitedThreadIsFreedItsStackCached) {
    setUp();
    int tag = 1;
    runQueueAdd(&core.queue, make(&tag));
    runUntilAllExit();
    CHECK_EQUAL(core.threadsFreed, 1);
    CHECK_EQUAL(core.stacksFreed, 0);
    CHECK_EQUAL(core.queue.cachedCount, 1);
}

// Linux's put_task_stack at the switch away, the struct kept by a reference as get_task_struct's.
TEST(anExitedThreadStillHeldGivesBackItsStackButKeepsItsStruct) {
    setUp();
    int tag = 1;
    struct Thread *thread = make(&tag);
    threadGet(thread);
    runQueueAdd(&core.queue, thread);
    runUntilAllExit();
    CHECK_EQUAL(core.queue.cachedCount, 1);
    CHECK_EQUAL(core.threadsFreed, 0);
    CHECK_EQUAL(thread->state, THREAD_DEAD);
    threadPut(thread);
    CHECK_EQUAL(core.threadsFreed, 1);
}

TEST(onlyTheLastPutFreesAnExitedThread) {
    setUp();
    int tag = 1;
    struct Thread *thread = make(&tag);
    threadGet(thread);
    threadGet(thread);
    runQueueAdd(&core.queue, thread);
    runUntilAllExit();
    threadPut(thread);
    CHECK_EQUAL(core.threadsFreed, 0);
    threadPut(thread);
    CHECK_EQUAL(core.threadsFreed, 1);
}

// A waker holding a reference to a thread that exited meanwhile: its dead state is no sleep, so nothing is queued.
TEST(wakingAnExitedThreadStillHeldWakesNothing) {
    setUp();
    int tag = 1;
    struct Thread *thread = make(&tag);
    threadGet(thread);
    runQueueAdd(&core.queue, thread);
    runUntilAllExit();
    CHECK(!threadWakeUp(thread, THREAD_NORMAL));
    CHECK(runQueueOnlyIdle(&core.queue));
    threadPut(thread);
}

// A count misused is reported, as Linux's refcount_warn_saturate, and the thread then leaks rather than being freed
// while someone may still hold it.
TEST(aMisusedCountIsReportedAndTheThreadNeverFreed) {
    setUp();
    int tag = 1;
    struct Thread *thread = make(&tag);
    thread->references.refs = INT_MAX;
    threadGet(thread);
    CHECK_EQUAL(core.brokenReference, thread);
    CHECK(strcmp(core.brokenProblem, "saturated; leaking memory") == 0);
    runQueueAdd(&core.queue, thread);
    runUntilAllExit();
    CHECK_EQUAL(core.threadsFreed, 0);
    free(thread);
}

TEST(stacksPastTheCacheAreFreed) {
    setUp();
    int tags[3] = {1, 2, 3};
    struct Thread *threads[3];
    for (int index = 0; index < 3; index++) {
        threads[index] = make(&tags[index]);
    }
    addHeld(threads, 3);
    runUntilAllExit();
    CHECK_EQUAL(core.threadsFreed, 3);
    CHECK_EQUAL(core.queue.cachedCount, STACK_CACHE_SIZE);
    CHECK_EQUAL(core.stacksFreed, 3 - STACK_CACHE_SIZE);
}

TEST(aCachedStackIsReusedCleared) {
    setUp();
    int tag = 1;
    runQueueAdd(&core.queue, make(&tag));
    runUntilAllExit();
    struct Thread *again = make(&tag);
    REQUIRE(again != nullptr);
    CHECK_EQUAL(core.stacksMade, 1);
    CHECK_EQUAL(core.queue.cachedCount, 0);
    // Cleared up to the new frame, as Linux clears a reused stack: no stale pointers from the thread before.
    const uint8_t *bytes = again->stack;
    size_t dirty = 0;
    for (size_t index = sizeof(uint64_t); index < KERNEL_STACK_SIZE - 256; index++) {
        dirty += bytes[index] != 0;
    }
    CHECK_EQUAL(dirty, 0);
    runQueueAdd(&core.queue, again);
    runUntilAllExit();
}

TEST(aNewThreadsStackEndsInTheMagic) {
    setUp();
    int tag = 1;
    struct Thread *thread = make(&tag);
    REQUIRE(thread != nullptr);
    CHECK_EQUAL(*(const uint64_t *)thread->stack, STACK_END_MAGIC);
    CHECK_EQUAL(*(const uint64_t *)core.idleStack, STACK_END_MAGIC);
    runQueueAdd(&core.queue, thread);
    runUntilAllExit();
}

static void overwriteStackEnd(void *) {
    *(uint64_t *)core.queue.current->stack = 0;
    threadYield();
}

TEST(anOverwrittenStackEndIsReportedAtTheSwitch) {
    setUp();
    struct Thread *thread = threadMake(&core.queue, overwriteStackEnd, nullptr, "overwrite");
    REQUIRE(thread != nullptr);
    runQueueAdd(&core.queue, thread);
    runUntilAllExit();
    CHECK_EQUAL(core.corrupted, thread);
}

TEST(aThreadIsNamedTruncatedAsLinux) {
    setUp();
    int tag = 1;
    struct Thread *thread = threadMake(&core.queue, twoTurns, &tag, "a-name-longer-than-fifteen");
    REQUIRE(thread != nullptr);
    CHECK_EQUAL(strlen(thread->name), THREAD_NAME_SIZE - 1);
    CHECK(strncmp(thread->name, "a-name-longer-t", THREAD_NAME_SIZE) == 0);
    runQueueAdd(&core.queue, thread);
    runUntilAllExit();
}

TEST(noStackMeansNoThread) {
    setUp();
    core.failStack = true;
    int tag = 1;
    CHECK_EQUAL(make(&tag), nullptr);
    CHECK_EQUAL(core.threadsMade, 0);
}

TEST(noThreadGivesItsStackBack) {
    setUp();
    core.failThread = true;
    int tag = 1;
    CHECK_EQUAL(make(&tag), nullptr);
    CHECK_EQUAL(core.stacksMade, 1);
    // Back to the cache, not lost.
    CHECK_EQUAL(core.queue.cachedCount + core.stacksFreed, 1);
}

// A second core whose queue threads are made for; this Windows thread stays core's.
static struct FakeCore other;

// other started with one stack in its cache, left by a thread run there; then core started, this thread's core again.
static void setUpOtherWithACachedStack(void) {
    fakeCoreStart(&other, BASE_SLICE, START_NS);
    int tag = 1;
    runQueueAdd(&other.queue, threadMake(&other.queue, twoTurns, &tag, "other"));
    for (unsigned turn = 0; turn < 100 && !runQueueOnlyIdle(&other.queue); turn++) {
        threadYield();
    }
    setUp();
}

static void freeUnrun(struct Thread *thread) {
    free(thread->stack);
    free(thread);
}

static void freeCached(struct FakeCore *fake) {
    while (fake->queue.cachedCount != 0) {
        free(fake->queue.cachedStacks[--fake->queue.cachedCount]);
    }
}

// The cache is guarded only by its own core's preemption, as Linux's cached_stacks: a thread made for another core
// takes from the maker's, as Linux's fork, never from the other core's, which that core may be giving back to.
TEST(aThreadMadeForAnotherCoreTakesTheMakersCachedStack) {
    setUpOtherWithACachedStack();
    int tag = 1;
    runQueueAdd(&core.queue, make(&tag));
    runUntilAllExit();
    REQUIRE(core.queue.cachedCount == 1);
    struct Thread *thread = threadMake(&other.queue, twoTurns, &tag, "for-other");
    REQUIRE(thread != nullptr);
    CHECK_EQUAL(thread->queue, &other.queue);
    CHECK_EQUAL(core.queue.cachedCount, 0);
    CHECK_EQUAL(other.queue.cachedCount, 1);
    CHECK_EQUAL(core.stacksMade + other.stacksMade, 2);
    freeUnrun(thread);
    freeCached(&other);
}

TEST(aThreadMadeForAnotherCoreIsAllocatedByTheMaker) {
    setUpOtherWithACachedStack();
    freeCached(&other);
    int tag = 1;
    struct Thread *thread = threadMake(&other.queue, twoTurns, &tag, "for-other");
    REQUIRE(thread != nullptr);
    CHECK_EQUAL(core.stacksMade, 1);
    CHECK_EQUAL(core.threadsMade, 1);
    CHECK_EQUAL(other.stacksMade, 1);
    CHECK_EQUAL(other.threadsMade, 1);
    freeUnrun(thread);
}

TEST(aThreadMadeForAnotherCoreFailingGivesTheStackToTheMakersCache) {
    setUpOtherWithACachedStack();
    core.failThread = true;
    int tag = 1;
    CHECK_EQUAL(threadMake(&other.queue, twoTurns, &tag, "for-other"), nullptr);
    CHECK_EQUAL(core.stacksMade, 1);
    CHECK_EQUAL(core.queue.cachedCount + core.stacksFreed, 1);
    CHECK_EQUAL(other.queue.cachedCount, 1);
    freeCached(&core);
    freeCached(&other);
}

// The slice's timer as each running thread saw it, by the index its argument points at.
static bool armedInThread[2];
static uint64_t deadlineInThread[2];

static void noteTimer(void *argument) {
    int index = *(int *)argument;
    armedInThread[index] = core.queue.sliceArmed;
    deadlineInThread[index] = core.queue.sliceDeadline;
}

static int timerIndexes[2] = {0, 1};

static void addTimerNoters(void) {
    armedInThread[0] = armedInThread[1] = false;
    struct Thread *threads[2] = {
        threadMake(&core.queue, noteTimer, &timerIndexes[0], "first"),
        threadMake(&core.queue, noteTimer, &timerIndexes[1], "second"),
    };
    addHeld(threads, 2);
}

TEST(aThreadAloneGetsNoSliceTimer) {
    setUp();
    struct Thread *thread = threadMake(&core.queue, noteTimer, &timerIndexes[0], "alone");
    addHeld(&thread, 1);
    armedInThread[0] = true;
    runUntilAllExit();
    CHECK(!armedInThread[0]);
    CHECK_EQUAL(core.arms, 0);
}

TEST(twoThreadsArmTheTimerForTheRunningOnesDeadline) {
    setUp();
    addTimerNoters();
    runUntilAllExit();
    CHECK(armedInThread[0]);
    // A new thread's deadline is half a slice on, at nice 0 the same in real time.
    CHECK_EQUAL(deadlineInThread[0], START_NS + BASE_SLICE / 2);
}

static uint64_t ranBeforeYield;

// Notes the timer; the first runs ranBeforeYield, then yields to the second, owed more.
static void runThenYield(void *argument) {
    noteTimer(argument);
    if (*(int *)argument == 0) {
        core.nowNs += ranBeforeYield;
        threadYield();
    }
}

static void runTwoYielding(uint64_t ran) {
    ranBeforeYield = ran;
    struct Thread *threads[2] = {
        threadMake(&core.queue, runThenYield, &timerIndexes[0], "first"),
        threadMake(&core.queue, runThenYield, &timerIndexes[1], "second"),
    };
    addHeld(threads, 2);
    runUntilAllExit();
}

TEST(aSwitchMovesTheTimerToTheNextThreadsDeadline) {
    setUp();
    runTwoYielding(10'000);
    CHECK_EQUAL(deadlineInThread[0], START_NS + BASE_SLICE / 2);
    CHECK_EQUAL(deadlineInThread[1], START_NS + 10'000 + BASE_SLICE / 2);
    CHECK_EQUAL(core.arms, 2);
}

TEST(aSwitchLeavesTheTimerWhereItWouldMoveByFiveMicrosecondsOrLess) {
    setUp();
    runTwoYielding(SLICE_TIMER_SLACK_NS);
    CHECK_EQUAL(deadlineInThread[1], START_NS + BASE_SLICE / 2);
    CHECK_EQUAL(core.arms, 1);
}

TEST(theTimerIsDisarmedOnceOneThreadIsLeft) {
    setUp();
    addTimerNoters();
    runUntilAllExit();
    // The first exited: the second ran alone, its timer gone.
    CHECK_EQUAL(core.arms, 1);
    CHECK(!armedInThread[1]);
    CHECK_EQUAL(core.disarms, 1);
    CHECK(!core.queue.sliceArmed);
}

static constexpr uint64_t SPIN_STEP_NS = 50'000;
static constexpr uint64_t SPIN_NS = 20'000'000;
static uint64_t spinEnd;
static uint64_t ranNs[3];
static int lastRunner;
static unsigned turnsTaken;

// Never yields: runs SPIN_STEP_NS at a time until the clock reaches spinEnd, the timer's interrupt raised whenever
// its deadline has passed.
static void spin(void *argument) {
    int tag = *(int *)argument;
    while (core.nowNs < spinEnd) {
        if (lastRunner != tag) {
            lastRunner = tag;
            turnsTaken++;
        }
        core.nowNs += SPIN_STEP_NS;
        ranNs[tag] += SPIN_STEP_NS;
        if (core.queue.sliceArmed && core.nowNs >= core.queue.sliceDeadline) {
            fakeCoreTimerInterrupt();
        }
    }
}

static void startSpinners(int *tags) {
    spinEnd = core.nowNs + SPIN_NS;
    lastRunner = 0;
    turnsTaken = 0;
    memset(ranNs, 0, sizeof(ranNs));
    struct Thread *threads[2] = {
        threadMake(&core.queue, spin, &tags[0], "spin-1"),
        threadMake(&core.queue, spin, &tags[1], "spin-2"),
    };
    addHeld(threads, 2);
}

TEST(threadsThatNeverYieldTakeTurnsByTheSliceTimer) {
    setUp();
    int tags[2] = {1, 2};
    startSpinners(tags);
    runUntilAllExit();
    // 20 ms of 2.1 ms slices, the first half one: about ten turns, the time shared evenly.
    CHECK(turnsTaken >= 8);
    CHECK(ranNs[1] >= SPIN_NS * 2 / 5);
    CHECK(ranNs[2] >= SPIN_NS * 2 / 5);
    CHECK_EQUAL(preemptCountRead(), PREEMPT_ENABLED);
}

static struct SpinLock heldLock;
static unsigned turnsWhileHeld;

// Holds a lock past several slices, the timer's interrupt raised as it passes: no switch until the release.
static void spinHolding(void *) {
    spinLock(&heldLock);
    unsigned turnsBefore = turnsTaken;
    for (unsigned step = 0; step < 3 * BASE_SLICE / SPIN_STEP_NS; step++) {
        core.nowNs += SPIN_STEP_NS;
        if (core.queue.sliceArmed && core.nowNs >= core.queue.sliceDeadline) {
            fakeCoreTimerInterrupt();
        }
    }
    turnsWhileHeld = turnsTaken - turnsBefore;
    CHECK(needResched());
    spinUnlock(&heldLock);
    // Switched at the release: the other ran, then came back here.
    CHECK(turnsTaken > turnsBefore);
}

static void countTurn(void *) {
    turnsTaken++;
}

TEST(aHeldSpinlockDefersPreemptionToItsRelease) {
    setUp();
    heldLock = (struct SpinLock){};
    turnsTaken = 0;
    turnsWhileHeld = UINT32_MAX;
    struct Thread *threads[2] = {
        threadMake(&core.queue, spinHolding, nullptr, "holder"),
        threadMake(&core.queue, countTurn, nullptr, "other"),
    };
    addHeld(threads, 2);
    runUntilAllExit();
    CHECK_EQUAL(turnsWhileHeld, 0);
    CHECK_EQUAL(turnsTaken, 1);
}

static void yieldHolding(void *) {
    spinLock(&heldLock);
    threadYield();
    spinUnlock(&heldLock);
}

TEST(yieldingWhileHoldingALockIsReportedAsSchedulingWhileAtomic) {
    setUp();
    heldLock = (struct SpinLock){};
    struct Thread *thread = threadMake(&core.queue, yieldHolding, nullptr, "holder");
    addHeld(&thread, 1);
    runUntilAllExit();
    CHECK_EQUAL(core.atomicThread, thread);
    // Its lock and the scheduler's own hold.
    CHECK_EQUAL(core.atomicCount, 2);
}

TEST(theSliceExpiringWithOnlyTheIdleThreadAsksForNothing) {
    setUp();
    runQueueSliceExpired(&core.queue);
    CHECK(!needResched());
}
