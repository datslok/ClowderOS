// Threads on one core (sched/thread.h), run for real on Windows: the test is the core's idle thread, the others run on
// heap stacks through the real switch, picked by EEVDF on a fake clock, yielding, exiting and preempted by a fake
// slice timer whose "interrupt" a spinning thread raises itself once the clock passes its deadline.
#include "arch/interrupt_flag.h"
#include "arch/preempt.h"
#include "fake_preempt.h"
#include "sched/thread.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

// The hooks behind the queue: heap stacks and threads, each allocation and free counted, one failure planted on
// demand; the clock; the slice's timer; what the queue reported.
struct FakeHooks {
    unsigned stacksMade;
    unsigned stacksFreed;
    unsigned threadsMade;
    unsigned threadsFreed;
    bool failStack;
    bool failThread;
    struct Thread *corrupted;
    struct Thread *atomicThread;
    uint64_t atomicCount;
    struct Thread *runningLast;
    unsigned runningCount;
    uint64_t nowNs;
    unsigned arms;
    unsigned disarms;
};

static void *allocateStack(void *context) {
    struct FakeHooks *hooks = context;
    if (hooks->failStack) {
        return nullptr;
    }
    hooks->stacksMade++;
    return calloc(1, KERNEL_STACK_SIZE);
}

static void freeStack(void *context, void *stack) {
    struct FakeHooks *hooks = context;
    hooks->stacksFreed++;
    free(stack);
}

static struct Thread *allocateThread(void *context) {
    struct FakeHooks *hooks = context;
    if (hooks->failThread) {
        return nullptr;
    }
    hooks->threadsMade++;
    return calloc(1, sizeof(struct Thread));
}

static void freeThread(void *context, struct Thread *thread) {
    struct FakeHooks *hooks = context;
    hooks->threadsFreed++;
    free(thread);
}

static void stackCorrupted(void *context, struct Thread *thread) {
    struct FakeHooks *hooks = context;
    hooks->corrupted = thread;
    // Repaired, as the kernel would have panicked: the test goes on.
    *(uint64_t *)thread->stack = STACK_END_MAGIC;
}

static void schedulingWhileAtomic(void *context, struct Thread *thread, uint64_t count) {
    struct FakeHooks *hooks = context;
    hooks->atomicThread = thread;
    hooks->atomicCount = count;
}

static void running(void *context, struct Thread *thread) {
    struct FakeHooks *hooks = context;
    hooks->runningLast = thread;
    hooks->runningCount++;
}

static uint64_t now(void *context) {
    return ((struct FakeHooks *)context)->nowNs;
}

static void armSlice(void *context, uint64_t) {
    ((struct FakeHooks *)context)->arms++;
}

static void disarmSlice(void *context) {
    ((struct FakeHooks *)context)->disarms++;
}

static struct FakeHooks fake;
static struct RunQueue queue;
static struct Thread idle;
static alignas(16) uint8_t idleStack[64];
// Linux's base slice on 4 cores: 2.1 ms.
static const uint64_t BASE_SLICE = 2'100'000;
static const uint64_t START_NS = 1'000'000'000;

static void preempt(void *) {
    runQueuePreempt(&queue);
}

static void preemptIrq(void *) {
    runQueuePreemptIrq(&queue);
}

static void setUp(void) {
    fake = (struct FakeHooks){.nowNs = START_NS};
    threadAdopt(&idle, "idle", idleStack);
    runQueueInit(&queue, &idle,
                 (struct RunQueueHooks){
                     .allocateStack = allocateStack,
                     .freeStack = freeStack,
                     .allocateThread = allocateThread,
                     .freeThread = freeThread,
                     .stackCorrupted = stackCorrupted,
                     .schedulingWhileAtomic = schedulingWhileAtomic,
                     .running = running,
                     .now = now,
                     .armSlice = armSlice,
                     .disarmSlice = disarmSlice,
                     .context = &fake,
                 },
                 BASE_SLICE);
    fakeInterruptsOn = true;
    fakePreemptCount = PREEMPT_ENABLED;
    fakePreempt = (struct FakePreempt){.schedule = preempt, .scheduleIrq = preemptIrq};
}

// The idle thread yields until every other thread has exited.
static void runUntilAllExit(void) {
    for (unsigned turn = 0; turn < 100 && !runQueueOnlyIdle(&queue); turn++) {
        runQueueYield(&queue);
    }
}

// Several added while preemption is held off, as the boot adds them with interrupts off: none runs until the idle
// thread yields.
static void addHeld(struct Thread **threads, size_t count) {
    preemptDisable();
    for (size_t index = 0; index < count; index++) {
        runQueueAdd(&queue, threads[index]);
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
    runQueueYield(&queue);
    record(tag);
}

static struct Thread *make(int *tag) {
    return threadMake(&queue, twoTurns, tag, "two-turns");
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
    CHECK_EQUAL(queue.current, &idle);
    CHECK_EQUAL(queue.fair.queued, 0);
}

TEST(aThreadAddedWhileTheIdleThreadRunsPreemptsItAtOnce) {
    setUp();
    stepCount = 0;
    int tag = 1;
    runQueueAdd(&queue, make(&tag));
    // It ran before the add returned, through its yield (nothing else queued) to its end.
    CHECK_EQUAL(stepCount, 2);
    CHECK(runQueueOnlyIdle(&queue));
    CHECK(!needResched());
}

TEST(aSwitchWantedWithInterruptsOffWaitsForThemAndTheNextChance) {
    setUp();
    stepCount = 0;
    int tag = 1;
    fakeInterruptsOn = false;
    runQueueAdd(&queue, make(&tag));
    CHECK_EQUAL(stepCount, 0);
    CHECK(needResched());
    cpuInterruptsOn();
    preemptDisable();
    preemptEnable();
    CHECK_EQUAL(stepCount, 2);
    CHECK(runQueueOnlyIdle(&queue));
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
    runQueueYield(&queue);
    // The thread ran once and yielded back: told of it, then of the idle thread.
    CHECK_EQUAL(fake.runningCount, 2);
    CHECK_EQUAL(fake.runningLast, &idle);
    runUntilAllExit();
}

TEST(yieldingWithNothingElseQueuedKeepsRunning) {
    setUp();
    runQueueYield(&queue);
    CHECK_EQUAL(queue.current, &idle);
    CHECK_EQUAL(fake.runningCount, 0);
    CHECK(fakeInterruptsOn);
    CHECK_EQUAL(preemptCountRead(), PREEMPT_ENABLED);
}

TEST(anExitedThreadIsFreedItsStackCached) {
    setUp();
    int tag = 1;
    runQueueAdd(&queue, make(&tag));
    runUntilAllExit();
    CHECK_EQUAL(fake.threadsFreed, 1);
    CHECK_EQUAL(fake.stacksFreed, 0);
    CHECK_EQUAL(queue.cachedCount, 1);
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
    CHECK_EQUAL(fake.threadsFreed, 3);
    CHECK_EQUAL(queue.cachedCount, STACK_CACHE_SIZE);
    CHECK_EQUAL(fake.stacksFreed, 3 - STACK_CACHE_SIZE);
}

TEST(aCachedStackIsReusedCleared) {
    setUp();
    int tag = 1;
    runQueueAdd(&queue, make(&tag));
    runUntilAllExit();
    struct Thread *again = make(&tag);
    REQUIRE(again != nullptr);
    CHECK_EQUAL(fake.stacksMade, 1);
    CHECK_EQUAL(queue.cachedCount, 0);
    // Cleared up to the new frame, as Linux clears a reused stack: no stale pointers from the thread before.
    const uint8_t *bytes = again->stack;
    size_t dirty = 0;
    for (size_t index = sizeof(uint64_t); index < KERNEL_STACK_SIZE - 256; index++) {
        dirty += bytes[index] != 0;
    }
    CHECK_EQUAL(dirty, 0);
    runQueueAdd(&queue, again);
    runUntilAllExit();
}

TEST(aNewThreadsStackEndsInTheMagic) {
    setUp();
    int tag = 1;
    struct Thread *thread = make(&tag);
    REQUIRE(thread != nullptr);
    CHECK_EQUAL(*(const uint64_t *)thread->stack, STACK_END_MAGIC);
    CHECK_EQUAL(*(const uint64_t *)idleStack, STACK_END_MAGIC);
    runQueueAdd(&queue, thread);
    runUntilAllExit();
}

static void overwriteStackEnd(void *) {
    *(uint64_t *)queue.current->stack = 0;
    runQueueYield(&queue);
}

TEST(anOverwrittenStackEndIsReportedAtTheSwitch) {
    setUp();
    struct Thread *thread = threadMake(&queue, overwriteStackEnd, nullptr, "overwrite");
    REQUIRE(thread != nullptr);
    runQueueAdd(&queue, thread);
    runUntilAllExit();
    CHECK_EQUAL(fake.corrupted, thread);
}

TEST(aThreadIsNamedTruncatedAsLinux) {
    setUp();
    int tag = 1;
    struct Thread *thread = threadMake(&queue, twoTurns, &tag, "a-name-longer-than-fifteen");
    REQUIRE(thread != nullptr);
    CHECK_EQUAL(strlen(thread->name), THREAD_NAME_SIZE - 1);
    CHECK(strncmp(thread->name, "a-name-longer-t", THREAD_NAME_SIZE) == 0);
    runQueueAdd(&queue, thread);
    runUntilAllExit();
}

TEST(noStackMeansNoThread) {
    setUp();
    fake.failStack = true;
    int tag = 1;
    CHECK_EQUAL(make(&tag), nullptr);
    CHECK_EQUAL(fake.threadsMade, 0);
}

TEST(noThreadGivesItsStackBack) {
    setUp();
    fake.failThread = true;
    int tag = 1;
    CHECK_EQUAL(make(&tag), nullptr);
    CHECK_EQUAL(fake.stacksMade, 1);
    // Back to the cache, not lost.
    CHECK_EQUAL(queue.cachedCount + fake.stacksFreed, 1);
}

// The slice's timer as each running thread saw it, by the index its argument points at.
static bool armedInThread[2];
static uint64_t deadlineInThread[2];

static void noteTimer(void *argument) {
    int index = *(int *)argument;
    armedInThread[index] = queue.sliceArmed;
    deadlineInThread[index] = queue.sliceDeadline;
}

static int timerIndexes[2] = {0, 1};

static void addTimerNoters(void) {
    armedInThread[0] = armedInThread[1] = false;
    struct Thread *threads[2] = {
        threadMake(&queue, noteTimer, &timerIndexes[0], "first"),
        threadMake(&queue, noteTimer, &timerIndexes[1], "second"),
    };
    addHeld(threads, 2);
}

TEST(aThreadAloneGetsNoSliceTimer) {
    setUp();
    struct Thread *thread = threadMake(&queue, noteTimer, &timerIndexes[0], "alone");
    addHeld(&thread, 1);
    armedInThread[0] = true;
    runUntilAllExit();
    CHECK(!armedInThread[0]);
    CHECK_EQUAL(fake.arms, 0);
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
        fake.nowNs += ranBeforeYield;
        runQueueYield(&queue);
    }
}

static void runTwoYielding(uint64_t ran) {
    ranBeforeYield = ran;
    struct Thread *threads[2] = {
        threadMake(&queue, runThenYield, &timerIndexes[0], "first"),
        threadMake(&queue, runThenYield, &timerIndexes[1], "second"),
    };
    addHeld(threads, 2);
    runUntilAllExit();
}

TEST(aSwitchMovesTheTimerToTheNextThreadsDeadline) {
    setUp();
    runTwoYielding(10'000);
    CHECK_EQUAL(deadlineInThread[0], START_NS + BASE_SLICE / 2);
    CHECK_EQUAL(deadlineInThread[1], START_NS + 10'000 + BASE_SLICE / 2);
    CHECK_EQUAL(fake.arms, 2);
}

TEST(aSwitchLeavesTheTimerWhereItWouldMoveByFiveMicrosecondsOrLess) {
    setUp();
    runTwoYielding(SLICE_TIMER_SLACK_NS);
    CHECK_EQUAL(deadlineInThread[1], START_NS + BASE_SLICE / 2);
    CHECK_EQUAL(fake.arms, 1);
}

TEST(theTimerIsDisarmedOnceOneThreadIsLeft) {
    setUp();
    addTimerNoters();
    runUntilAllExit();
    // The first exited: the second ran alone, its timer gone.
    CHECK_EQUAL(fake.arms, 1);
    CHECK(!armedInThread[1]);
    CHECK_EQUAL(fake.disarms, 1);
    CHECK(!queue.sliceArmed);
}

// What the fake timer's interrupt does, in the kernel's order (irq/exceptions.c): in a hard interrupt, the expiry,
// out again, the switch if due on the return.
static void timerInterrupt(void) {
    bool wasOn = fakeInterruptsOn;
    fakeInterruptsOn = false;
    preemptCountAdd(HARDIRQ_OFFSET);
    runQueueSliceExpired(&queue);
    preemptCountAdd(-HARDIRQ_OFFSET);
    preemptOnInterruptReturn(wasOn ? CPU_FLAGS_INTERRUPTS : 0);
    fakeInterruptsOn = wasOn;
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
    while (fake.nowNs < spinEnd) {
        if (lastRunner != tag) {
            lastRunner = tag;
            turnsTaken++;
        }
        fake.nowNs += SPIN_STEP_NS;
        ranNs[tag] += SPIN_STEP_NS;
        if (queue.sliceArmed && fake.nowNs >= queue.sliceDeadline) {
            timerInterrupt();
        }
    }
}

static void startSpinners(int *tags) {
    spinEnd = fake.nowNs + SPIN_NS;
    lastRunner = 0;
    turnsTaken = 0;
    memset(ranNs, 0, sizeof(ranNs));
    struct Thread *threads[2] = {
        threadMake(&queue, spin, &tags[0], "spin-1"),
        threadMake(&queue, spin, &tags[1], "spin-2"),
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
        fake.nowNs += SPIN_STEP_NS;
        if (queue.sliceArmed && fake.nowNs >= queue.sliceDeadline) {
            timerInterrupt();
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
        threadMake(&queue, spinHolding, nullptr, "holder"),
        threadMake(&queue, countTurn, nullptr, "other"),
    };
    addHeld(threads, 2);
    runUntilAllExit();
    CHECK_EQUAL(turnsWhileHeld, 0);
    CHECK_EQUAL(turnsTaken, 1);
}

static void yieldHolding(void *) {
    spinLock(&heldLock);
    runQueueYield(&queue);
    spinUnlock(&heldLock);
}

TEST(yieldingWhileHoldingALockIsReportedAsSchedulingWhileAtomic) {
    setUp();
    heldLock = (struct SpinLock){};
    struct Thread *thread = threadMake(&queue, yieldHolding, nullptr, "holder");
    addHeld(&thread, 1);
    runUntilAllExit();
    CHECK_EQUAL(fake.atomicThread, thread);
    // Its lock and the scheduler's own hold.
    CHECK_EQUAL(fake.atomicCount, 2);
}

TEST(theSliceExpiringWithOnlyTheIdleThreadAsksForNothing) {
    setUp();
    runQueueSliceExpired(&queue);
    CHECK(!needResched());
}
