// The pull before idling (sched/balance.h) over queues of real threads on one Windows thread: which level, group,
// queue and thread a newly idle core takes, what it never takes, and what bounds it (the machine's overload, the idle
// average against each level's measured cost).
#include "arch/spinlock.h"
#include "sched/balance.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

static constexpr unsigned CORES = 8;
static constexpr unsigned PER_CORE = 5;
static constexpr uint64_t US = 1'000;
static constexpr uint64_t MS = 1'000'000;
static constexpr uint64_t SECOND = 1'000'000'000;

static struct RunQueue queues[CORES];
static struct Thread idles[CORES];
static struct Thread blocked[CORES];
static struct Thread threads[CORES][PER_CORE];
static struct RunQueue *table[CORES];
static uint64_t masks[CORES];
static struct SchedCores cores;
// The clock, moved by step at each read: what balancing costs.
static uint64_t clockNs;
static uint64_t clockStep;

static uint64_t fakeNow(void *) {
    clockNs += clockStep;
    return clockNs;
}

static void *allocate(void *, size_t size) {
    return calloc(1, size);
}

// 4 cores of 2 threads (core n % 4, thread n / 4); cores 0-1 under one cache, 2-3 another.
static const struct SchedPlace TWO_CACHES[CORES] = {
    {.core = 0, .cache = 0, .online = true}, {.core = 1, .cache = 0, .online = true},
    {.core = 2, .cache = 8, .online = true}, {.core = 3, .cache = 8, .online = true},
    {.core = 0, .cache = 0, .online = true}, {.core = 1, .cache = 0, .online = true},
    {.core = 2, .cache = 8, .online = true}, {.core = 3, .cache = 8, .online = true},
};

// 8 cores of one thread under one cache: one level, each core its own group.
static const struct SchedPlace PLAIN[CORES] = {
    {.core = 0, .online = true}, {.core = 1, .online = true}, {.core = 2, .online = true}, {.core = 3, .online = true},
    {.core = 4, .online = true}, {.core = 5, .online = true}, {.core = 6, .online = true}, {.core = 7, .online = true},
};

// Every core idle, the clock at 10 s, balancing costing nothing.
static void startCores(const struct SchedPlace places[]) {
    clockNs = 10 * SECOND;
    clockStep = 0;
    REQUIRE(schedTopologyBuild(&cores.topology, places, CORES, allocate, nullptr));
    cores.queues = table;
    cores.balanceMasks = masks;
    cores.overloaded = false;
    memset(threads, 0, sizeof(threads));
    for (unsigned core = 0; core < CORES; core++) {
        runQueueInit(&queues[core], &idles[core], (struct RunQueueHooks){.now = fakeNow}, 3 * MS);
        queues[core].number = core;
        queues[core].cores = &cores;
        table[core] = &queues[core];
    }
}

static void stopCores(void) {
    free(cores.topology.memory);
}

// core runs its first thread, count - 1 waiting behind it, each of nice; the waiting ones last ran long ago.
static void fillNice(unsigned core, unsigned count, int nice) {
    struct RunQueue *queue = &queues[core];
    for (unsigned index = 0; index < count; index++) {
        struct Thread *thread = &threads[core][index];
        *thread = (struct Thread){.queue = queue};
        fairEntityInit(&thread->fair, nice);
        fairEnqueue(&queue->fair, &thread->fair, true, clockNs);
        if (queue->fair.queued == 2) {
            balanceQueuedSecond(queue);
        }
    }
    fairSetNext(&queue->fair, &threads[core][0].fair, clockNs);
    queue->current = &threads[core][0];
    threads[core][0].onCore = true;
}

static void fill(unsigned core, unsigned count) {
    fillNice(core, count, 0);
}

// core's thread has just gone to sleep, nothing queued: its pull, with its lock held as the scheduler holds it.
static bool idleOn(unsigned core) {
    blocked[core] = (struct Thread){.queue = &queues[core], .onCore = true};
    queues[core].current = &blocked[core];
    spinLock(&queues[core].lock);
    bool pulled = balanceNewIdle(&queues[core]);
    spinUnlock(&queues[core].lock);
    return pulled;
}

// The one thread core holds now.
static struct Thread *heldBy(unsigned core) {
    struct FairEntity *entity = fairColdest(&queues[core].fair);
    return entity != nullptr ? (struct Thread *)((char *)entity - offsetof(struct Thread, fair)) : nullptr;
}

static bool pulledFrom(unsigned core, unsigned from, unsigned index) {
    return queues[core].fair.queued == 1 && heldBy(core) == &threads[from][index] &&
           threads[from][index].queue == &queues[core] && threads[from][index].fair.onQueue;
}

// Linux's detach_tasks walks cfs_tasks from its tail: the thread queued longest ago and not run since goes first.
TEST(aNewlyIdleCorePullsTheColdestWaitingThread) {
    startCores(PLAIN);
    fill(1, 3);
    CHECK(idleOn(0));
    CHECK(pulledFrom(0, 1, 1));
    CHECK_EQUAL(queues[1].fair.queued, 2u);
    CHECK_EQUAL(queues[1].fair.load, 2ULL * NICE_0_WEIGHT);
    CHECK_EQUAL(queues[0].newIdle.stamp, 0ULL);
    stopCores();
}

// With CONFIG_PREEMPTION Linux's newly idle pull stops at one thread, "to minimize the critical section".
TEST(oneThreadIsPulledAtATime) {
    startCores(PLAIN);
    fill(1, 4);
    CHECK(idleOn(0));
    CHECK_EQUAL(queues[0].fair.queued, 1u);
    CHECK_EQUAL(queues[1].fair.queued, 3u);
    stopCores();
}

// One thread on each busy core: nothing waits, nothing moves, and the scan of the whole machine clears its overload.
TEST(nothingIsPulledWhenNoThreadWaits) {
    startCores(PLAIN);
    fill(1, 1);
    fill(2, 1);
    cores.overloaded = true;
    CHECK(!idleOn(0));
    CHECK_EQUAL(queues[0].fair.queued, 0u);
    CHECK(!cores.overloaded);
    CHECK(queues[0].newIdle.stamp != 0);
    stopCores();
}

// Linux's root domain overloaded: set as a queue reaches two threads; while clear, no core balances.
TEST(onlyAnOverloadedMachineIsBalanced) {
    startCores(PLAIN);
    fill(1, 2);
    CHECK(cores.overloaded);
    cores.overloaded = false;
    CHECK(!idleOn(0));
    cores.overloaded = true;
    CHECK(idleOn(0));
    stopCores();
}

// The running thread is never taken, nor the last one: a queue of one running thread gives nothing.
TEST(theRunningThreadStays) {
    startCores(PLAIN);
    fill(1, 2);
    CHECK(idleOn(0));
    CHECK(pulledFrom(0, 1, 1));
    CHECK(queues[1].current == &threads[1][0] && threads[1][0].queue == &queues[1]);
    CHECK(!idleOn(2));
    stopCores();
}

// Cold or not, the running thread stays where it runs: here the only other thread is bound.
TEST(aColdRunningThreadStaysToo) {
    startCores(PLAIN);
    fill(1, 2);
    threads[1][1].pinned = true;
    threads[1][0].fair.execStart = 0;
    CHECK(!idleOn(0));
    CHECK_EQUAL(queues[1].fair.queued, 2u);
    stopCores();
}

// A thread bound to its core never moves; a queue holding only bound threads is ruled out and the level surveyed
// again, so a less busy queue gives its free thread (Linux's LBF_ALL_PINNED).
TEST(aQueueOfBoundThreadsIsSkippedForTheNextBusiest) {
    startCores(PLAIN);
    fill(1, 4);
    for (unsigned index = 0; index < 4; index++) {
        threads[1][index].pinned = true;
    }
    fill(2, 2);
    CHECK(idleOn(0));
    CHECK(pulledFrom(0, 2, 1));
    CHECK_EQUAL(queues[1].fair.queued, 4u);
    stopCores();
}

// A thread asleep owing time, kept queued (delayed), is not moved: it is not waiting to run.
TEST(aDelayedThreadIsNotPulled) {
    startCores(PLAIN);
    fill(1, 3);
    threads[1][1].fair.delayed = true;
    CHECK(idleOn(0));
    CHECK(pulledFrom(0, 1, 2));
    stopCores();
}

// Linux's task_hot: a thread run within 500 us keeps its cache warm and stays, unless the cores share one (SMT
// siblings).
TEST(aCacheHotThreadStaysUnlessTheCoresAreSiblings) {
    startCores(TWO_CACHES);
    fill(1, 2);
    threads[1][1].fair.execStart = clockNs - 400 * US;
    CHECK(!idleOn(0));
    CHECK(idleOn(5));
    CHECK(pulledFrom(5, 1, 1));
    stopCores();
}

// At 500 us it is cold, and goes.
TEST(aThreadIdleForTheMigrationCostIsCold) {
    startCores(TWO_CACHES);
    fill(1, 2);
    threads[1][1].fair.execStart = clockNs - 500 * US;
    CHECK(idleOn(0));
    CHECK(pulledFrom(0, 1, 1));
    stopCores();
}

// Levels from the nearest: a waiting thread on this core's sibling is taken before a busier core's under the cache.
TEST(theSiblingIsBalancedFirst) {
    startCores(TWO_CACHES);
    fill(4, 2);
    fill(1, 4);
    CHECK(idleOn(0));
    CHECK(pulledFrom(0, 4, 1));
    stopCores();
}

// The whole machine last: a thread waiting under another, overloaded cache is pulled when none waits under this one.
TEST(aThreadUnderAnotherCacheIsPulledLast) {
    startCores(TWO_CACHES);
    fill(2, 2);
    fill(3, 1);
    fill(6, 1);
    fill(7, 1);
    fill(1, 1);
    CHECK(idleOn(0));
    CHECK(pulledFrom(0, 2, 1));
    stopCores();
}

// Linux leaves a cache with spare room to its own idle cores while it has at most one idle core more than this one's.
TEST(aCacheWithIdleCoresOfItsOwnKeepsItsThread) {
    startCores(TWO_CACHES);
    fill(2, 2);
    fill(1, 1);
    CHECK(!idleOn(0));
    CHECK_EQUAL(queues[2].fair.queued, 2u);
    stopCores();
}

// Of two overloaded groups, the one with the higher average load (the heavier threads) gives.
TEST(theHeavierOverloadedGroupGives) {
    startCores(PLAIN);
    fill(1, 2);
    fillNice(2, 2, -5);
    fill(3, 2);
    CHECK(idleOn(0));
    CHECK(pulledFrom(0, 2, 1));
    stopCores();
}

// Of groups with spare room, the busiest has the fewest idle cores, not the most threads: cache {1, 2}, one thread
// and one idle core, against {3-7}, two threads on core 3 and three idle cores. Its one thread is running, so
// nothing moves, though core 3 has one waiting. Core 0 is a cache of its own, so its only level is the machine's,
// whose groups are still the caches (Linux builds them before dropping the levels below).
TEST(theBusiestGroupHasTheFewestIdleCores) {
    static const struct SchedPlace threeCaches[CORES] = {
        {.core = 0, .cache = 0, .online = true}, {.core = 1, .cache = 1, .online = true},
        {.core = 2, .cache = 1, .online = true}, {.core = 3, .cache = 2, .online = true},
        {.core = 4, .cache = 2, .online = true}, {.core = 5, .cache = 2, .online = true},
        {.core = 6, .cache = 2, .online = true}, {.core = 7, .cache = 2, .online = true},
    };
    startCores(threeCaches);
    fill(1, 1);
    fill(3, 2);
    fill(4, 1);
    CHECK(!idleOn(0));
    CHECK_EQUAL(queues[3].fair.queued, 2u);
    stopCores();
}

// Of groups with spare room and as many idle cores, the one with more threads: cache {4-7}, three threads, over
// {1, 2, 3}, one.
TEST(onEqualIdleCoresTheGroupWithMoreThreadsGives) {
    static const struct SchedPlace places[CORES] = {
        {.core = 0, .cache = 0, .online = true}, {.core = 1, .cache = 1, .online = true},
        {.core = 2, .cache = 1, .online = true}, {.core = 3, .cache = 1, .online = true},
        {.core = 4, .cache = 2, .online = true}, {.core = 5, .cache = 2, .online = true},
        {.core = 6, .cache = 2, .online = true}, {.core = 7, .cache = 2, .online = true},
    };
    startCores(places);
    fill(1, 1);
    fill(4, 2);
    fill(5, 1);
    CHECK(idleOn(0));
    CHECK(pulledFrom(0, 4, 1));
    stopCores();
}

// Linux's sibling_imbalance evens threads per core, not per group: three cores holding one thread against two holding
// two is uneven, though the counts differ by one.
TEST(spreadingEvensThreadsPerCore) {
    static const struct SchedPlace places[CORES] = {
        {.core = 0, .cache = 0, .online = true}, {.core = 1, .cache = 0, .online = true},
        {.core = 2, .cache = 1, .online = true}, {.core = 3, .cache = 1, .online = true},
        {.core = 4, .cache = 0, .online = true}, {.core = 5, .cache = 2, .online = true},
        {.core = 6, .cache = 2, .online = true}, {.core = 7, .cache = 2, .online = true},
    };
    startCores(places);
    fill(1, 1);
    fill(2, 2);
    CHECK(idleOn(0));
    CHECK(pulledFrom(0, 2, 1));
    stopCores();
}

// An empty group facing one with two threads takes one, though per core the counts are near even (Linux: "take
// advantage of resource in an empty sched group").
TEST(anEmptyGroupTakesFromAGroupOfTwo) {
    static const struct SchedPlace places[CORES] = {
        {.core = 0, .cache = 0, .online = true}, {.core = 1, .cache = 1, .online = true},
        {.core = 2, .cache = 1, .online = true}, {.core = 3, .cache = 1, .online = true},
        {.core = 4, .cache = 1, .online = true}, {.core = 5, .cache = 2, .online = true},
        {.core = 6, .cache = 2, .online = true}, {.core = 7, .cache = 2, .online = true},
    };
    startCores(places);
    fill(1, 2);
    CHECK(idleOn(0));
    CHECK(pulledFrom(0, 1, 1));
    stopCores();
}

// Within a cache, the busiest group's queue with the most threads gives: core 5's three over its sibling 1's two.
TEST(withinACacheTheQueueWithTheMostThreadsGives) {
    startCores(TWO_CACHES);
    fill(1, 2);
    fill(5, 3);
    CHECK(idleOn(0));
    CHECK(pulledFrom(0, 5, 1));
    stopCores();
}

// Only a queue whose threads are all bound is ruled out for another try: one whose free threads are cache-hot ends
// the level, though a less busy queue has a cold one.
TEST(aQueueOfHotThreadsEndsTheLevel) {
    startCores(PLAIN);
    fill(1, 3);
    threads[1][1].fair.execStart = clockNs - 100 * US;
    threads[1][2].fair.execStart = clockNs - 100 * US;
    fill(2, 2);
    CHECK(!idleOn(0));
    CHECK_EQUAL(queues[2].fair.queued, 2u);
    stopCores();
}

// An overloaded group is busier than a fully busy one however heavy: core 2's two threads give, not core 1's one of
// nice -5.
TEST(anOverloadedGroupBeatsAFullyBusyOne) {
    startCores(PLAIN);
    fillNice(1, 1, -5);
    fill(2, 2);
    CHECK(idleOn(0));
    CHECK(pulledFrom(0, 2, 1));
    stopCores();
}

// A local cache already above the machine's average load takes none: its waiting threads bound, it is busier than
// the other overloaded cache.
TEST(anOverloadedCacheBusierThanTheOtherTakesNothing) {
    startCores(TWO_CACHES);
    fill(1, 5);
    for (unsigned index = 0; index < 5; index++) {
        threads[1][index].pinned = true;
    }
    fill(4, 1);
    fill(5, 1);
    fill(2, 3);
    fill(3, 1);
    fill(6, 1);
    fill(7, 1);
    CHECK(!idleOn(0));
    CHECK_EQUAL(queues[2].fair.queued, 3u);
    stopCores();
}

// Moving load, the queue with the most load gives, not the most threads: core 3's two of nice -3 over core 2's three
// of nice 0, the local cache light (nice 19) so the imbalance fits a thread of nice -3.
TEST(movingLoadTheHeaviestQueueGives) {
    startCores(TWO_CACHES);
    fillNice(1, 3, 19);
    for (unsigned index = 0; index < 3; index++) {
        threads[1][index].pinned = true;
    }
    fillNice(4, 1, 19);
    fillNice(5, 1, 19);
    fill(2, 3);
    fillNice(3, 2, -3);
    fill(6, 1);
    fill(7, 1);
    CHECK(idleOn(0));
    CHECK(pulledFrom(0, 3, 1));
    stopCores();
}

// A thread on its way here by the wake list, Linux's ttwu_pending: no pull.
TEST(aPendingWakeSkipsThePull) {
    startCores(PLAIN);
    fill(1, 2);
    struct Thread waking = {};
    lockFreePush(&queues[0].wakeList, &waking.wakeNode);
    CHECK(!idleOn(0));
    CHECK_EQUAL(queues[0].fair.queued, 0u);
    stopCores();
}

// Each level's balance is timed by the clock, and its worst kept: here two reads of 10 us, the source's and the end.
TEST(eachLevelsBalanceIsTimed) {
    startCores(PLAIN);
    clockStep = 10 * US;
    fill(1, 2);
    CHECK(idleOn(0));
    CHECK_EQUAL(queues[0].newIdle.levelCost[SCHED_LEVEL_CACHE], 20 * US);
    CHECK_EQUAL(queues[0].newIdle.maxCost, BALANCE_MIGRATION_COST_NS);
    stopCores();
}

// The average idle time below a level's cost skips it: a pull would delay the next wake more than it gains.
TEST(aLevelCostingMoreThanTheAverageIdleIsSkipped) {
    startCores(PLAIN);
    fill(1, 2);
    struct RunQueueIdle *idle = &queues[0].newIdle;
    idle->levelCost[SCHED_LEVEL_CACHE] = 50 * US;
    idle->levelDecay[SCHED_LEVEL_CACHE] = clockNs;
    idle->average = 50 * US - 1;
    CHECK(!idleOn(0));
    idle->average = 50 * US;
    CHECK(idleOn(0));
    stopCores();
}

// Levels stop once the time spent so far and the next level's cost pass the idle average: the sibling's level took
// 30 us, so the cache's, costing 500 us, does not fit in 520.
TEST(levelsStopWhenTheirCostsPassTheIdleAverage) {
    startCores(TWO_CACHES);
    clockStep = 30 * US;
    fill(1, 2);
    struct RunQueueIdle *idle = &queues[0].newIdle;
    for (unsigned level = 0; level < SCHED_LEVELS; level++) {
        idle->levelDecay[level] = clockNs;
    }
    idle->levelCost[SCHED_LEVEL_SMT] = 100 * US;
    idle->levelCost[SCHED_LEVEL_CACHE] = 500 * US;
    idle->average = 520 * US;
    CHECK(!idleOn(0));
    CHECK_EQUAL(queues[1].fair.queued, 2u);
    idle->average = 560 * US;
    CHECK(idleOn(0));
    stopCores();
}

// An overloaded cache of its own (its waiting threads bound) takes load from a more overloaded one, as much as evens
// both with the machine's average: here one thread of nice 0, Linux's migrate_load.
TEST(anOverloadedCacheTakesLoadFromABusierOne) {
    startCores(TWO_CACHES);
    fill(1, 3);
    for (unsigned index = 0; index < 3; index++) {
        threads[1][index].pinned = true;
    }
    fill(4, 1);
    fill(5, 1);
    fill(2, 4);
    fill(3, 1);
    fill(6, 1);
    fill(7, 1);
    CHECK(idleOn(0));
    CHECK(pulledFrom(0, 2, 1));
    stopCores();
}

// A whole pull costing more than any before raises the core's worst, which caps its idle average at twice it.
TEST(theWorstWholePullIsKept) {
    startCores(PLAIN);
    clockStep = 400 * US;
    fill(1, 2);
    CHECK(idleOn(0));
    CHECK_EQUAL(queues[0].newIdle.maxCost, 800 * US);
    stopCores();
}

// Linux's update_newidle_cost: about 1% a second, 253/256 for each second since the last decay.
TEST(aLevelsCostDecaysEachSecond) {
    startCores(PLAIN);
    queues[0].newIdle.levelCost[SCHED_LEVEL_CACHE] = 256 * 256 * US;
    queues[0].newIdle.levelDecay[SCHED_LEVEL_CACHE] = clockNs;
    clockNs += 2 * SECOND + 1;
    CHECK(!idleOn(0));
    CHECK_EQUAL(queues[0].newIdle.levelCost[SCHED_LEVEL_CACHE], 253ULL * 253 * US);
    // Linux's sched_balance_domains: once a level decayed, the core's worst is the levels' sum, at least 500 us.
    CHECK_EQUAL(queues[0].newIdle.maxCost, 253ULL * 253 * US);
    stopCores();
}

// Linux's update_rq_avg_idle: the idle time since a pull found nothing moves the average an eighth of the way, which
// never exceeds twice the worst balance.
TEST(theIdleAverageMovesAnEighthTowardEachIdle) {
    startCores(PLAIN);
    CHECK_EQUAL(queues[0].newIdle.average, 2 * BALANCE_MIGRATION_COST_NS);
    CHECK(!idleOn(0));
    balanceIdleEnds(&queues[0], clockNs + 200 * US);
    CHECK_EQUAL(queues[0].newIdle.average, 1 * MS - 100 * US);
    CHECK_EQUAL(queues[0].newIdle.stamp, 0ULL);
    balanceIdleEnds(&queues[0], clockNs + 5 * MS);
    CHECK_EQUAL(queues[0].newIdle.average, 1 * MS - 100 * US);
    CHECK(!idleOn(0));
    balanceIdleEnds(&queues[0], clockNs + 100 * MS);
    CHECK_EQUAL(queues[0].newIdle.average, 2 * BALANCE_MIGRATION_COST_NS);
    stopCores();
}

// Before the cores are known nothing balances, and each queue starts with Linux's values.
TEST(noBalanceBeforeTheCoresAreKnown) {
    startCores(PLAIN);
    fill(1, 2);
    queues[0].cores = nullptr;
    CHECK(!idleOn(0));
    CHECK_EQUAL(queues[0].newIdle.maxCost, BALANCE_MIGRATION_COST_NS);
    stopCores();
}
