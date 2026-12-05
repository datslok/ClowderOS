// Wait queues on one core (sched/wait.h), their threads run for real as thread_test.c's: waitEvent's sleep only while
// its condition fails, a wake for one waking every plain waiter and one exclusive, exclusive ones in their order, woken
// entries off the queue, and the lockless looks.
#include "arch/preempt.h"
#include "fake_core.h"
#include "sched/wait.h"
#include "test.h"

static struct FakeCore core;
static struct WaitQueue waitQueue;
static bool condition;

static constexpr size_t STEPS_MOST = 16;
static int steps[STEPS_MOST];
static size_t stepCount;

static void setUp(void) {
    fakeCoreStart(&core, 2'100'000, 1'000'000'000);
    waitQueueInit(&waitQueue);
    condition = false;
    stepCount = 0;
}

static void record(int value) {
    if (stepCount < STEPS_MOST) {
        steps[stepCount++] = value;
    }
}

static void start(ThreadFunction *function, void *argument) {
    struct Thread *thread = threadMake(&core.queue, function, argument, "waiter");
    REQUIRE(thread != nullptr);
    runQueueAdd(&core.queue, thread);
}

static void waitForCondition(void *) {
    waitEvent(&waitQueue, condition);
    record(1);
}

TEST(waitEventWithItsConditionTrueNeverSleeps) {
    setUp();
    condition = true;
    start(waitForCondition, nullptr);
    CHECK_EQUAL(stepCount, 1);
    // Into the thread and back to the idle thread as it exited: no sleep between.
    CHECK_EQUAL(core.runningCount, 2);
    CHECK(!waitQueueActive(&waitQueue));
}

TEST(waitEventSleepsAgainWhenWokenWithItsConditionFalse) {
    setUp();
    start(waitForCondition, nullptr);
    CHECK_EQUAL(stepCount, 0);
    CHECK(waitQueueActive(&waitQueue));
    wakeUp(&waitQueue);
    CHECK_EQUAL(stepCount, 0);
    // The wake took it off; it put itself back.
    CHECK(waitQueueActive(&waitQueue));
    condition = true;
    wakeUp(&waitQueue);
    CHECK_EQUAL(stepCount, 1);
    CHECK(!waitQueueActive(&waitQueue));
    CHECK(runQueueOnlyIdle(&core.queue));
}

static void waitExclusivelyForCondition(void *argument) {
    waitEventExclusive(&waitQueue, condition);
    record(*(int *)argument);
}

// Linux's wait_event_interruptible_exclusive as pipes use it: a wake for one wakes one, and a waiter woken with its
// condition still false waits again, still exclusive, behind those already there.
TEST(waitEventExclusiveWakesOneAtATimeAndRequeuesAtTheTail) {
    setUp();
    int tags[3] = {1, 2, 3};
    for (int index = 0; index < 3; index++) {
        start(waitExclusivelyForCondition, &tags[index]);
    }
    wakeUp(&waitQueue);
    CHECK_EQUAL(stepCount, 0);
    condition = true;
    CHECK_EQUAL(waitWake(&waitQueue, THREAD_NORMAL, 1), 1u);
    REQUIRE_EQUAL(stepCount, 1);
    // The first, woken with its condition false, went back behind the other two.
    CHECK_EQUAL(steps[0], 2);
    wakeUpAll(&waitQueue);
    CHECK_EQUAL(stepCount, 3);
    CHECK(runQueueOnlyIdle(&core.queue));
}

struct Waiter {
    int tag;
    bool exclusive;
};

// One sleep on the queue, woken once.
static void waitOnce(void *argument) {
    const struct Waiter *waiter = argument;
    struct WaitEntry entry;
    waitEntryInit(&entry);
    if (waiter->exclusive) {
        waitPrepareExclusive(&waitQueue, &entry, THREAD_UNINTERRUPTIBLE);
    } else {
        waitPrepare(&waitQueue, &entry, THREAD_UNINTERRUPTIBLE);
    }
    threadSchedule();
    waitFinish(&waitQueue, &entry);
    record(waiter->tag);
}

static unsigned recorded(int tag) {
    unsigned count = 0;
    for (size_t index = 0; index < stepCount; index++) {
        count += steps[index] == tag;
    }
    return count;
}

TEST(aWakeForOneWakesEveryPlainWaiterAndOneExclusive) {
    setUp();
    struct Waiter waiters[] = {
        {.tag = 1, .exclusive = true},
        {.tag = 2, .exclusive = false},
        {.tag = 3, .exclusive = true},
        {.tag = 4, .exclusive = false},
    };
    for (unsigned index = 0; index < 4; index++) {
        start(waitOnce, &waiters[index]);
    }
    CHECK_EQUAL(waitWake(&waitQueue, THREAD_NORMAL, 1), 1);
    REQUIRE_EQUAL(stepCount, 3);
    CHECK_EQUAL(recorded(1), 1);
    CHECK_EQUAL(recorded(2), 1);
    CHECK_EQUAL(recorded(4), 1);
    CHECK_EQUAL(waitWake(&waitQueue, THREAD_NORMAL, 0), 1);
    CHECK_EQUAL(recorded(3), 1);
    CHECK(!waitQueueActive(&waitQueue));
}

TEST(exclusiveWaitersWakeInTheOrderTheyCame) {
    setUp();
    struct Waiter waiters[] = {
        {.tag = 1, .exclusive = true},
        {.tag = 2, .exclusive = true},
        {.tag = 3, .exclusive = true},
    };
    for (unsigned index = 0; index < 3; index++) {
        start(waitOnce, &waiters[index]);
    }
    for (unsigned index = 0; index < 3; index++) {
        wakeUp(&waitQueue);
    }
    REQUIRE_EQUAL(stepCount, 3);
    for (unsigned index = 0; index < 3; index++) {
        CHECK_EQUAL(steps[index], (int)index + 1);
    }
}

// Off the queue by the wake itself, before the woken threads run (preemption held off until checked).
TEST(aWokenWaiterIsTakenOffTheQueueByItsWake) {
    setUp();
    struct Waiter waiters[] = {
        {.tag = 1, .exclusive = true},
        {.tag = 2, .exclusive = false},
    };
    for (unsigned index = 0; index < 2; index++) {
        start(waitOnce, &waiters[index]);
    }
    preemptDisable();
    wakeUpAll(&waitQueue);
    CHECK(!waitQueueActive(&waitQueue));
    CHECK_EQUAL(stepCount, 0);
    preemptEnable();
    CHECK_EQUAL(stepCount, 2);
}

TEST(aWakeOfStatesNoWaiterIsInWakesNone) {
    setUp();
    struct Waiter waiter = {.tag = 1, .exclusive = true};
    start(waitOnce, &waiter);
    CHECK_EQUAL(waitWake(&waitQueue, THREAD_INTERRUPTIBLE, 1), 0);
    CHECK(waitQueueActive(&waitQueue));
    wakeUpAll(&waitQueue);
    CHECK_EQUAL(stepCount, 1);
}

static bool sleeperSeen;

// Prepares, finds its condition already true, finishes unwoken: finish takes its entry off.
static void finishUnwoken(void *) {
    struct WaitEntry entry;
    waitEntryInit(&entry);
    waitPrepare(&waitQueue, &entry, THREAD_UNINTERRUPTIBLE);
    sleeperSeen = waitQueueHasSleeper(&waitQueue);
    waitFinish(&waitQueue, &entry);
    CHECK_EQUAL(currentThread()->state, THREAD_RUNNING);
    record(1);
}

TEST(finishTakesAnUnwokenEntryOffTheQueue) {
    setUp();
    sleeperSeen = false;
    start(finishUnwoken, nullptr);
    CHECK(sleeperSeen);
    CHECK_EQUAL(stepCount, 1);
    CHECK(!waitQueueHasSleeper(&waitQueue));
}
