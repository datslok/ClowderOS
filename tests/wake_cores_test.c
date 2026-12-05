// Wakes across cores (sched/thread.h), Windows threads standing in for cores, each running its run queue's idle loop
// and taking its kicks: an idle core woken through its wake list, a busy one sharing the cache queued under its lock
// and kicked to preempt, one with another cache always by its list, a waker waiting out a thread's old core, and two
// cores' threads ping-ponging thousands of times on wait queues, no wake lost.
#include "arch/spinlock.h"
#include "fake_core.h"
#include "sched/place.h"
#include "sched/stress.h"
#include "sched/wait.h"
#include "test.h"
#include "thread_helpers.h"

#include <stdlib.h>

static constexpr unsigned CORES = 3;
static const uint64_t BASE_SLICE = 2'100'000;
static const uint64_t START_NS = 1'000'000'000;

static struct FakeCore cores[CORES];
static struct SpinNodes nodes[CORES];
static thread_local unsigned threadCore;
static struct TestThread *coreThreads[CORES];
static unsigned coresStarted;
static bool stopCores;

static unsigned currentCore(void) {
    return threadCore;
}

// A core's idle loop: its kicks taken until the test stops it, as the kernel's halt and interrupt.
static void coreLoop(void *argument) {
    threadCore = (unsigned)(uintptr_t)argument;
    fakeCoreStart(&cores[threadCore], BASE_SLICE, START_NS);
    __atomic_add_fetch(&coresStarted, 1, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&stopCores, __ATOMIC_ACQUIRE)) {
        if (!fakeCoreTakeKick()) {
            testThreadYield();
        }
    }
}

static bool coresRunning;

// Cores a failed test left running (it stopped at its first REQUIRE) stopped, so the next test's start does not pull
// their queues from under them and crash the whole run before its failures are named.
static void stopLeftCores(void) {
    if (!coresRunning) {
        return;
    }
    __atomic_store_n(&stopCores, true, __ATOMIC_RELEASE);
    for (unsigned core = 1; core < CORES; core++) {
        testThreadJoin(coreThreads[core]);
    }
    coresRunning = false;
}

// The test's own thread is core 0; the others start their loops.
static void startCores(void) {
    stopLeftCores();
    coresRunning = true;
    spinLockUseCores(&(struct SpinCores){.nodes = nodes, .count = CORES, .thisCore = currentCore});
    threadCore = 0;
    fakeCoreStart(&cores[0], BASE_SLICE, START_NS);
    coresStarted = 1;
    stopCores = false;
    for (unsigned core = 1; core < CORES; core++) {
        coreThreads[core] = testThreadStart(coreLoop, (void *)(uintptr_t)core);
        REQUIRE(coreThreads[core] != nullptr);
    }
    TEST_WAIT_FOR(__atomic_load_n(&coresStarted, __ATOMIC_ACQUIRE) == CORES);
}

static void stopAllCores(void) {
    __atomic_store_n(&stopCores, true, __ATOMIC_RELEASE);
    coresRunning = false;
    for (unsigned core = 1; core < CORES; core++) {
        REQUIRE(testThreadJoin(coreThreads[core]));
    }
}

static bool asleepOff(const struct Thread *thread) {
    return __atomic_load_n(&thread->state, __ATOMIC_ACQUIRE) == THREAD_UNINTERRUPTIBLE &&
           !__atomic_load_n(&thread->onCore, __ATOMIC_ACQUIRE);
}

static bool wokenCondition;
static bool sleeperDone;
static bool spinnerStopped;
static bool ranWhileSpinning;
static unsigned sleeperWokeOn;

// Sleeps until woken with the condition true; notes whether the spinner on its core still spun, and where it woke.
static void sleeper(void *) {
    for (;;) {
        threadSetState(currentThread(), THREAD_UNINTERRUPTIBLE);
        if (__atomic_load_n(&wokenCondition, __ATOMIC_ACQUIRE)) {
            break;
        }
        threadSchedule();
    }
    threadSetState(currentThread(), THREAD_RUNNING);
    ranWhileSpinning = !__atomic_load_n(&spinnerStopped, __ATOMIC_ACQUIRE);
    // fakeCoreHere, a call into another file, not threadCore: this thread may have slept on another core.
    sleeperWokeOn = (unsigned)(fakeCoreHere() - cores);
    __atomic_store_n(&sleeperDone, true, __ATOMIC_RELEASE);
}

static bool spinnerRunning;
static bool releaseSpinner;

// Keeps its core busy, taking kicks as interrupts would come, until the sleeper ran, the test lets it go, or a limit
// passes.
static void spinner(void *) {
    __atomic_store_n(&spinnerRunning, true, __ATOMIC_RELEASE);
    uint64_t started = testThreadNow_ms();
    while (!__atomic_load_n(&sleeperDone, __ATOMIC_ACQUIRE) && !__atomic_load_n(&releaseSpinner, __ATOMIC_ACQUIRE) &&
           testThreadNow_ms() - started < TEST_WAIT_LIMIT_MS) {
        fakeCoreTakeKick();
    }
    __atomic_store_n(&spinnerStopped, true, __ATOMIC_RELEASE);
}

// A sleeper started on core 1 and asleep there, off its stack; with busy, a spinner then running there.
static struct Thread *sleepOnCore1(bool shortSlice, bool busy) {
    wokenCondition = false;
    sleeperDone = false;
    spinnerStopped = false;
    spinnerRunning = false;
    releaseSpinner = false;
    ranWhileSpinning = false;
    struct Thread *thread = threadMake(&cores[1].queue, sleeper, nullptr, "sleeper");
    REQUIRE(thread != nullptr);
    if (shortSlice) {
        fairEntitySetSlice(&thread->fair, SLICE_MIN_NS);
    }
    runQueueAdd(&cores[1].queue, thread);
    TEST_WAIT_FOR(asleepOff(thread));
    if (busy) {
        struct Thread *spin = threadMake(&cores[1].queue, spinner, nullptr, "spinner");
        REQUIRE(spin != nullptr);
        // As the boot test's: a long slice, so only the kick's preemption lets the woken thread in soon.
        fairEntitySetSlice(&spin->fair, SLICE_MAX_NS);
        runQueueAdd(&cores[1].queue, spin);
        TEST_WAIT_FOR(__atomic_load_n(&spinnerRunning, __ATOMIC_ACQUIRE));
    }
    return thread;
}

static void wakeFromCore0(struct Thread *thread) {
    __atomic_store_n(&wokenCondition, true, __ATOMIC_RELEASE);
    CHECK(threadWakeUp(thread, THREAD_NORMAL));
    TEST_WAIT_FOR(__atomic_load_n(&sleeperDone, __ATOMIC_ACQUIRE));
}

static void finish(void) {
    TEST_WAIT_FOR(runQueueOnlyIdle(&cores[1].queue));
    stopAllCores();
}

TEST(anIdleCoreIsWokenThroughItsWakeList) {
    startCores();
    struct Thread *thread = sleepOnCore1(false, false);
    unsigned kicksBefore = __atomic_load_n(&cores[1].kicksSent, __ATOMIC_RELAXED);
    wakeFromCore0(thread);
    CHECK_EQUAL(cores[1].queue.wakes.listed, 1);
    CHECK_EQUAL(cores[1].queue.wakes.remote, 0);
    CHECK_EQUAL(__atomic_load_n(&cores[1].kicksSent, __ATOMIC_RELAXED) - kicksBefore, 1);
    finish();
}

TEST(aBusyCoreSharingTheCacheIsQueuedUnderItsLockAndKickedToPreempt) {
    startCores();
    struct Thread *thread = sleepOnCore1(true, true);
    wakeFromCore0(thread);
    CHECK(ranWhileSpinning);
    CHECK_EQUAL(cores[1].queue.wakes.remote, 1);
    CHECK_EQUAL(cores[1].queue.wakes.listed, 0);
    finish();
}

// The spinner's slice, taken at the wake's placement: not shorter, so no preemption (a shorter one would, Linux's
// PREEMPT_SHORT), but two now share the busy core, which is kicked to arm its slice timer.
TEST(aWakeThatDoesNotPreemptArmsTheBusyCoresSliceTimer) {
    startCores();
    struct Thread *thread = sleepOnCore1(false, true);
    fairEntitySetSlice(&thread->fair, SLICE_MAX_NS);
    unsigned armsBefore = cores[1].arms;
    __atomic_store_n(&wokenCondition, true, __ATOMIC_RELEASE);
    CHECK(threadWakeUp(thread, THREAD_NORMAL));
    TEST_WAIT_FOR(__atomic_load_n(&cores[1].queue.sliceArmed, __ATOMIC_ACQUIRE));
    CHECK_EQUAL(cores[1].arms, armsBefore + 1);
    CHECK(!__atomic_load_n(&sleeperDone, __ATOMIC_ACQUIRE));
    __atomic_store_n(&releaseSpinner, true, __ATOMIC_RELEASE);
    TEST_WAIT_FOR(__atomic_load_n(&sleeperDone, __ATOMIC_ACQUIRE));
    finish();
}

static void *allocate(void *, size_t size) {
    return calloc(1, size);
}

// The cores under one cache, each queue given them as schedStartCores does (sched/place.h).
static struct SchedCores *placeCores(void) {
    static struct SchedCores placed;
    static struct RunQueue *queues[CORES];
    struct SchedPlace places[CORES];
    for (unsigned core = 0; core < CORES; core++) {
        places[core] = (struct SchedPlace){.core = core, .online = true};
        queues[core] = &cores[core].queue;
    }
    REQUIRE(schedTopologyBuild(&placed.topology, places, CORES, allocate, nullptr));
    placed.queues = queues;
    static uint64_t masks[CORES];
    static uint64_t idleMap[1];
    placed.balanceMasks = masks;
    idleMap[0] = 0;
    placed.idleCores = idleMap;
    for (unsigned core = 0; core < CORES; core++) {
        cores[core].queue.number = core;
        __atomic_store_n(&cores[core].queue.cores, &placed, __ATOMIC_RELEASE);
    }
    return &placed;
}

// Woken from idle core 0, which shares the cache with its busy core 1 (Linux's wake_affine_idle): the thread moves to
// core 0 and runs there at once, as the waker's preemption ends.
TEST(aThreadWokenFromAnIdleCoreSharingTheCacheMovesThere) {
    startCores();
    struct Thread *thread = sleepOnCore1(false, true);
    struct SchedCores *placed = placeCores();
    sleeperWokeOn = CORES;
    // The clocks stand still: the sleeper started with half the idle core's util, 512, the spinner half the rest.
    CHECK_EQUAL(fairLoadAt(&cores[1].queue.fair, START_NS).average.utilAvg, 768ull);
    wakeFromCore0(thread);
    CHECK_EQUAL(sleeperWokeOn, 0u);
    CHECK_EQUAL(cores[0].queue.wakes.local, 1);
    CHECK_EQUAL(cores[1].queue.wakes.remote + cores[1].queue.wakes.listed, 0);
    __atomic_store_n(&releaseSpinner, true, __ATOMIC_RELEASE);
    finish();
    // The spinner exited there; the sleeper's load left with it (fairMoveAsleep), or 512 would stay for good.
    CHECK_EQUAL(fairLoadAt(&cores[1].queue.fair, START_NS).average.utilAvg, 0ull);
    free(placed->topology.memory);
}

static unsigned waiterRanOn;

static void waiter(void *) {
    waiterRanOn = (unsigned)(fakeCoreHere() - cores);
}

// A thread made and queued on core 0, from core 0.
static struct Thread *threadCreateHere(ThreadFunction *function) {
    struct Thread *thread = threadMake(&cores[0].queue, function, nullptr, "own");
    if (thread != nullptr) {
        runQueueAdd(&cores[0].queue, thread);
    }
    return thread;
}

// Core 0, its pick finding nothing, pulls the thread waiting behind core 1's spinner and runs it (sched/balance.h),
// as Linux's pick_next_task_fair calls sched_balance_newidle; without the pull it would wait there for the spinner.
TEST(anIdlingCorePullsAThreadWaitingOnABusyCore) {
    startCores();
    sleeperDone = false;
    spinnerStopped = false;
    spinnerRunning = false;
    releaseSpinner = false;
    struct SchedCores *placed = placeCores();
    struct Thread *spin = threadMake(&cores[1].queue, spinner, nullptr, "spinner");
    REQUIRE(spin != nullptr);
    fairEntitySetSlice(&spin->fair, SLICE_MAX_NS);
    runQueueAdd(&cores[1].queue, spin);
    TEST_WAIT_FOR(__atomic_load_n(&spinnerRunning, __ATOMIC_ACQUIRE));
    waiterRanOn = CORES;
    struct Thread *waiting = threadMake(&cores[1].queue, waiter, nullptr, "waiter");
    REQUIRE(waiting != nullptr);
    // As long a slice as the spinner's, so it waits rather than preempt it by a shorter one (PREEMPT_SHORT).
    fairEntitySetSlice(&waiting->fair, SLICE_MAX_NS);
    runQueueAdd(&cores[1].queue, waiting);
    CHECK(placed->overloaded);
    threadSchedule();
    CHECK_EQUAL(waiterRanOn, 0u);
    CHECK(!__atomic_load_n(&spinnerStopped, __ATOMIC_ACQUIRE));
    // Its exit found nothing to pull, so core 0 idled from then: 200 us later a thread of its own ends the idle, and
    // the average moves an eighth of the way from 1 ms (Linux's put_prev_task_idle).
    CHECK(cores[0].queue.newIdle.stamp != 0);
    // Switching to its idle thread marked it in the machine's idle map, to be kicked (sched/nohz.h).
    CHECK((placed->idleCores[0] & 1) != 0 && cores[0].queue.balance.idleMarked);
    cores[0].nowNs += 200'000;
    struct Thread *own = threadCreateHere(waiter);
    threadSchedule();
    CHECK(own != nullptr);
    CHECK_EQUAL(cores[0].queue.newIdle.average, 900'000ULL);
    __atomic_store_n(&releaseSpinner, true, __ATOMIC_RELEASE);
    finish();
    free(placed->topology.memory);
}

TEST(aCoreWithAnotherCacheTakesEveryWakeOnItsList) {
    startCores();
    cores[1].queue.cacheId = 1;
    struct Thread *thread = sleepOnCore1(true, true);
    wakeFromCore0(thread);
    CHECK(ranWhileSpinning);
    CHECK_EQUAL(cores[1].queue.wakes.listed, 1);
    CHECK_EQUAL(cores[1].queue.wakes.remote, 0);
    finish();
}

static struct Thread *stillOnCore;
static bool cleared;
static constexpr uint64_t OLD_CORE_LEAVES_MS = 20;

// The old core leaving the thread's stack late: onCore cleared some milliseconds after the wake began.
static void leaveLate(void *) {
    uint64_t started = testThreadNow_ms();
    while (testThreadNow_ms() - started < OLD_CORE_LEAVES_MS) {
        testThreadYield();
    }
    __atomic_store_n(&cleared, true, __ATOMIC_RELEASE);
    __atomic_store_n(&stillOnCore->onCore, false, __ATOMIC_RELEASE);
}

// A busy core sharing the cache takes no list: the waker waits until the old core is off the stack.
TEST(aWakerWaitsForTheOldCoreToLeaveTheThreadsStack) {
    startCores();
    // A shorter slice, so the woken thread preempts the spinner waiting for it.
    stillOnCore = sleepOnCore1(true, true);
    cleared = false;
    __atomic_store_n(&stillOnCore->onCore, true, __ATOMIC_RELEASE);
    struct TestThread *leaver = testThreadStart(leaveLate, nullptr);
    REQUIRE(leaver != nullptr);
    __atomic_store_n(&wokenCondition, true, __ATOMIC_RELEASE);
    CHECK(threadWakeUp(stillOnCore, THREAD_NORMAL));
    CHECK(__atomic_load_n(&cleared, __ATOMIC_ACQUIRE));
    REQUIRE(testThreadJoin(leaver));
    TEST_WAIT_FOR(__atomic_load_n(&sleeperDone, __ATOMIC_ACQUIRE));
    finish();
}

// An idle core's thread still being switched away from: its wake goes on the list at once, the core queues it.
TEST(aThreadStillOnAnIdleCoreIsLeftToThatCoresList) {
    startCores();
    struct Thread *thread = sleepOnCore1(false, false);
    __atomic_store_n(&thread->onCore, true, __ATOMIC_RELEASE);
    __atomic_store_n(&wokenCondition, true, __ATOMIC_RELEASE);
    CHECK(threadWakeUp(thread, THREAD_NORMAL));
    CHECK_EQUAL(__atomic_load_n(&thread->state, __ATOMIC_ACQUIRE), THREAD_WAKING);
    __atomic_store_n(&thread->onCore, false, __ATOMIC_RELEASE);
    TEST_WAIT_FOR(__atomic_load_n(&sleeperDone, __ATOMIC_ACQUIRE));
    CHECK_EQUAL(cores[1].queue.wakes.listed, 1);
    finish();
}

static bool mayExit;
static bool exiting;

static void exitWhenLetGo(void *) {
    __atomic_store_n(&exiting, true, __ATOMIC_RELEASE);
    while (!__atomic_load_n(&mayExit, __ATOMIC_ACQUIRE)) {
        testThreadYield();
    }
}

// Linux's set_special_state: the dead state is set under the thread's wake lock, so a waker holding it (which may
// have read an older sleep state, and would write its own over the dead one) is waited for.
TEST(anExitWaitsForAWakerHoldingTheThreadsWakeLock) {
    startCores();
    mayExit = false;
    exiting = false;
    struct Thread *thread = threadMake(&cores[1].queue, exitWhenLetGo, nullptr, "exiter");
    REQUIRE(thread != nullptr);
    threadGet(thread);
    runQueueAdd(&cores[1].queue, thread);
    TEST_WAIT_FOR(__atomic_load_n(&exiting, __ATOMIC_ACQUIRE));
    uint64_t flags = spinLockIrqSave(&thread->wakeLock);
    __atomic_store_n(&mayExit, true, __ATOMIC_RELEASE);
    uint64_t started = testThreadNow_ms();
    while (testThreadNow_ms() - started < OLD_CORE_LEAVES_MS) {
        testThreadYield();
    }
    CHECK(__atomic_load_n(&thread->state, __ATOMIC_ACQUIRE) != THREAD_DEAD);
    spinUnlockIrqRestore(&thread->wakeLock, flags);
    TEST_WAIT_FOR(__atomic_load_n(&thread->state, __ATOMIC_ACQUIRE) == THREAD_DEAD);
    finish();
    threadPut(thread);
}

static struct Stress stress;

// Linux's hackbench on cores 1 and 2, the workers alternating: each wake of a sleeper on the other core crosses by
// its wake list or its lock, thousands of times, and every message arrives once and in order.
TEST(hackbenchAcrossTwoCoresLosesNoMessageAndNoWake) {
    startCores();
    stressInit(&stress, 2, STRESS_PAIRS_MAX, 500);
    for (unsigned core = 1; core < CORES; core++) {
        cores[core].queue.number = core;
    }
    for (unsigned index = 0; index < stressWorkerCount(&stress); index++) {
        struct RunQueue *queue = &cores[1 + index % 2].queue;
        struct Thread *thread = threadMake(queue, stressWork, &stress.workers[index], "stress");
        REQUIRE(thread != nullptr);
        runQueueAdd(queue, thread);
    }
    TEST_WAIT_FOR(stressDone(&stress));
    CHECK_EQUAL(stressWrong(&stress), 0u);
    CHECK_EQUAL(stress.cores, 0b110ull);
    CHECK(cores[1].queue.wakes.listed + cores[1].queue.wakes.remote + cores[2].queue.wakes.listed +
              cores[2].queue.wakes.remote >
          0);
    finish();
}

static constexpr unsigned ROUNDS = 5'000;

static struct WaitQueue pingQueue;
static struct WaitQueue pongQueue;
static unsigned pinged;
static unsigned ponged;
static unsigned playersDone;

static void pinger(void *) {
    for (unsigned round = 1; round <= ROUNDS; round++) {
        __atomic_store_n(&pinged, round, __ATOMIC_RELEASE);
        wakeUp(&pongQueue);
        waitEvent(&pingQueue, __atomic_load_n(&ponged, __ATOMIC_ACQUIRE) == round);
    }
    __atomic_add_fetch(&playersDone, 1, __ATOMIC_RELEASE);
}

static void ponger(void *) {
    for (unsigned round = 1; round <= ROUNDS; round++) {
        waitEvent(&pongQueue, __atomic_load_n(&pinged, __ATOMIC_ACQUIRE) == round);
        __atomic_store_n(&ponged, round, __ATOMIC_RELEASE);
        wakeUp(&pingQueue);
    }
    __atomic_add_fetch(&playersDone, 1, __ATOMIC_RELEASE);
}

TEST(threadsOnTwoCoresPingPongWithoutLosingAWake) {
    startCores();
    waitQueueInit(&pingQueue);
    waitQueueInit(&pongQueue);
    pinged = 0;
    ponged = 0;
    playersDone = 0;
    struct Thread *players[2] = {
        threadMake(&cores[1].queue, ponger, nullptr, "ponger"),
        threadMake(&cores[2].queue, pinger, nullptr, "pinger"),
    };
    REQUIRE(players[0] != nullptr && players[1] != nullptr);
    runQueueAdd(&cores[1].queue, players[0]);
    runQueueAdd(&cores[2].queue, players[1]);
    TEST_WAIT_FOR(__atomic_load_n(&playersDone, __ATOMIC_ACQUIRE) == 2);
    CHECK_EQUAL(ponged, ROUNDS);
    TEST_WAIT_FOR(runQueueOnlyIdle(&cores[2].queue));
    finish();
}
