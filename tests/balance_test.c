// The pull before idling and an idle core's balance (sched/balance.h) over queues of real threads on one Windows
// thread: which level, group, queue and thread a newly idle core takes, what it never takes, and what bounds it (the
// machine's overload, the idle average against each level's measured cost); for an idle core, how much it moves, when
// each level is due, which core of a group balances, and when a cache-hot thread moves after all.
#include "arch/preempt.h"
#include "balance_helpers.h"
#include "fake_core.h"
#include "test.h"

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

// The heavier by PELT's load, not by weights: core 2's threads of nice -5 (6242) slept until lately and averaged 1500,
// under core 1's 2048, found first and not passed by core 3's equal 2048.
TEST(theHeavierOverloadedGroupIsHeavierByAveragedLoad) {
    startCores(PLAIN);
    fill(1, 2);
    fillNice(2, 2, -5);
    fill(3, 2);
    setPelt(2, 1500, 2 * SCHED_CAPACITY_SCALE, SCHED_CAPACITY_SCALE);
    CHECK(idleOn(0));
    CHECK(pulledFrom(0, 1, 1));
    stopCores();
}

// Which core core 0 pulls from, core 1 or 2, each with two threads, core 1's runnable and util set: core 1 is found
// first, so of two overloaded cores (equal load) it gives.
static unsigned overloadedGiver(uint64_t runnable, uint64_t util) {
    startCores(PLAIN);
    fill(1, 2);
    fill(2, 2);
    setPelt(1, 2 * NICE_0_WEIGHT, runnable, util);
    REQUIRE(idleOn(0));
    unsigned giver = pulledFrom(0, 1, 1) ? 1 : pulledFrom(0, 2, 1) ? 2 : CORES;
    stopCores();
    return giver;
}

// Linux's group_is_overloaded: more threads than cores is overloaded only once util or runnable passes the capacity
// by the level's margin (117% in a cache): util 876 (x 117 > 1024 x 100) or runnable 1199 (x 100 > 1024 x 117).
// Below both, core 1 has spare room, and core 2, overloaded, is busier.
TEST(twoThreadsOnACoreAreOverloadedOnlyPastTheMargin) {
    CHECK_EQUAL(overloadedGiver(875, 875), 2u);
    CHECK_EQUAL(overloadedGiver(875, 876), 1u);
    CHECK_EQUAL(overloadedGiver(1198, 875), 2u);
    CHECK_EQUAL(overloadedGiver(1199, 875), 1u);
}

// Whether core 0 pulls from core 4, whose two threads leave its cache {4, 5} fully busy only if core 5's sleepers'
// runnable or util, set, pass group_has_capacity's margin. Caches: {0, 6, 7} idle, {1, 2, 3} fully busy (a thread
// each), found first; of two fully busy the later is busier (Linux's avg_load is 0 there), else {4, 5} has spare
// and {1, 2, 3}, whose threads run alone, gives nothing.
static bool pulledFromAFullyBusyPair(uint64_t runnable, uint64_t util) {
    static const struct SchedPlace places[CORES] = {
        {.core = 0, .cache = 0, .online = true}, {.core = 1, .cache = 1, .online = true},
        {.core = 2, .cache = 1, .online = true}, {.core = 3, .cache = 1, .online = true},
        {.core = 4, .cache = 2, .online = true}, {.core = 5, .cache = 2, .online = true},
        {.core = 6, .cache = 0, .online = true}, {.core = 7, .cache = 0, .online = true},
    };
    startCores(places);
    fill(1, 1);
    fill(2, 1);
    fill(3, 1);
    fill(4, 2);
    setPelt(4, 2 * NICE_0_WEIGHT, 2 * SCHED_CAPACITY_SCALE, SCHED_CAPACITY_SCALE);
    setPelt(5, 0, runnable, util);
    bool pulled = idleOn(0) && pulledFrom(0, 4, 1);
    stopCores();
    return pulled;
}

// Linux's group_has_capacity: as many threads as cores still has room while util is under the capacity by the
// margin and runnable not over it: {4, 5} of capacity 2048 is full from util 1751 (x 117 > 2048 x 100) or runnable
// 2397 (x 100 > 2048 x 117), core 4's 1024 and 2048 included.
TEST(asManyThreadsAsCoresIsFullOnlyPastTheMargin) {
    CHECK(!pulledFromAFullyBusyPair(0, 726));
    CHECK(pulledFromAFullyBusyPair(0, 727));
    CHECK(!pulledFromAFullyBusyPair(348, 0));
    CHECK(pulledFromAFullyBusyPair(349, 0));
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

// The queue with the most load by PELT gives, not by queued weights: core 3's two threads of nice -3 (3982) have
// averaged 3000 (they slept until lately), under core 2's three of nice 0 (3072). The rest as above.
TEST(movingLoadTheQueueWithTheMostAveragedLoadGives) {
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
    setPelt(3, 3000, 2 * SCHED_CAPACITY_SCALE, SCHED_CAPACITY_SCALE);
    CHECK(idleOn(0));
    CHECK(pulledFrom(0, 2, 1));
    stopCores();
}

// A thread counts at its load average against the imbalance, not its weight: core 3's waiting thread of nice -10
// (9548) averaged 1991, under the imbalance of min(2275 - 1147, 1147 - 18) x 4 = 4512 (core 3 at 3982 as above).
TEST(aThreadMovesByItsAveragedLoad) {
    startCores(TWO_CACHES);
    fillNice(1, 3, 19);
    for (unsigned index = 0; index < 3; index++) {
        threads[1][index].pinned = true;
    }
    fillNice(4, 1, 19);
    fillNice(5, 1, 19);
    fill(2, 3);
    fillNice(3, 2, -10);
    fill(6, 1);
    fill(7, 1);
    setPelt(3, 3982, 2 * SCHED_CAPACITY_SCALE, SCHED_CAPACITY_SCALE);
    threads[3][1].fair.average.loadAvg = 1991;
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

// Linux's sched_balance_newidle moves the core's next balance forward to when its first level is due: its last
// balance (never, 0) and its interval, as many ms as the level has cores.
TEST(aNewlyIdleCoreBringsItsNextBalanceForward) {
    startCores(PLAIN);
    queues[0].balance.next = UINT64_MAX;
    CHECK(!idleOn(0));
    CHECK_EQUAL(queues[0].balance.next, 8 * MS);
    stopCores();
}

// An idle core's balance, done for it by core self at the clock's now: its next balance returned.
static uint64_t balanceFor(unsigned core, unsigned self) {
    fakeCoreUseQueue(&queues[self]);
    return balanceIdleCore(&queues[self], &queues[core], clockNs);
}

// Unlike a newly idle core's pull, an idle core's balance moves threads up to the imbalance: half the difference
// between the two cores, here two of four. Each move asks the core given it to switch: this one by its reschedule bit,
// another by its kick.
TEST(anIdleCoresBalanceMovesUpToTheImbalance) {
    startCores(PLAIN);
    fill(1, 4);
    CHECK_EQUAL(balanceFor(2, 0), clockNs + 8 * MS);
    CHECK_EQUAL(queues[2].fair.queued, 2u);
    CHECK_EQUAL(queues[1].fair.queued, 2u);
    CHECK(threads[1][1].queue == &queues[2] && threads[1][2].queue == &queues[2]);
    CHECK_EQUAL(kicksSent[2], 1u);
    CHECK(!needResched());
    fill(3, 4);
    balanceFor(0, 0);
    CHECK_EQUAL(queues[0].fair.queued, 2u);
    CHECK(needResched());
    stopCores();
}

// A level is balanced once its interval has passed since its last balance; a level found balanced doubles its
// interval, up to twice its cores in ms.
TEST(aBalancedLevelWaitsTwiceAsLongUpToTwiceItsCores) {
    startCores(PLAIN);
    CHECK_EQUAL(balanceFor(0, 0), clockNs + 16 * MS);
    CHECK_EQUAL(queues[0].balance.interval[SCHED_LEVEL_CACHE], 16u);
    fill(1, 3);
    clockNs += 15 * MS;
    balanceFor(0, 0);
    CHECK_EQUAL(queues[0].fair.queued, 0u);
    clockNs += 1 * MS;
    balanceFor(0, 0);
    CHECK_EQUAL(queues[0].fair.queued, 1u);
    CHECK_EQUAL(queues[0].balance.interval[SCHED_LEVEL_CACHE], 0u);
    stopCores();
}

TEST(theIntervalStopsDoublingAtTwiceTheCores) {
    startCores(PLAIN);
    for (unsigned balance = 0; balance < 3; balance++) {
        balanceFor(0, 0);
        clockNs += SECOND;
    }
    CHECK_EQUAL(queues[0].balance.interval[SCHED_LEVEL_CACHE], 16u);
    stopCores();
}

// Linux's MAX_PINNED_INTERVAL: a level whose only waiting threads are bound backs off to 512 ms.
TEST(aLevelOfBoundThreadsBacksOffTo512Ms) {
    startCores(PLAIN);
    fill(1, 3);
    for (unsigned index = 0; index < 3; index++) {
        threads[1][index].pinned = true;
    }
    for (unsigned balance = 0; balance < 6; balance++) {
        balanceFor(0, 0);
        clockNs += SECOND;
    }
    CHECK_EQUAL(queues[0].balance.interval[SCHED_LEVEL_CACHE], 512u);
    balanceFor(0, 0);
    CHECK_EQUAL(queues[0].balance.interval[SCHED_LEVEL_CACHE], 512u);
    CHECK_EQUAL(queues[1].fair.queued, 3u);
    stopCores();
}

// Linux's nr_balance_failed against cache_nice_tries: a cache-hot thread stays until the level failed more often
// than its tries (1 within a cache), then moves, which ends the count.
TEST(aCacheHotThreadMovesOnceTheLevelFailedMoreThanItsTries) {
    startCores(TWO_CACHES);
    fill(1, 2);
    for (unsigned balance = 1; balance <= 2; balance++) {
        threads[1][1].fair.execStart = clockNs - 100 * US;
        balanceFor(0, 0);
        CHECK_EQUAL(queues[0].fair.queued, 0u);
        CHECK_EQUAL(queues[0].balance.failed[SCHED_LEVEL_CACHE], balance);
        clockNs += SECOND;
    }
    threads[1][1].fair.execStart = clockNs - 100 * US;
    balanceFor(0, 0);
    CHECK(pulledFrom(0, 1, 1));
    CHECK_EQUAL(queues[0].balance.failed[SCHED_LEVEL_CACHE], 0u);
    stopCores();
}

// Linux's should_we_balance: above a core's own threads, one core of the group balances, its first wholly idle core.
// Core 0's sibling 4 is busy, core 1 and its sibling 5 idle: core 1 takes from the other, overloaded cache, core 0 not.
// Its room, 3072 of util, holds both of core 2's waiting threads (new, util 256 and 128).
TEST(aGroupsFirstWhollyIdleCoreBalancesForIt) {
    startCores(TWO_CACHES);
    fill(4, 1);
    fill(2, 3);
    fill(3, 1);
    fill(6, 1);
    fill(7, 1);
    balanceFor(0, 0);
    CHECK_EQUAL(queues[2].fair.queued, 3u);
    balanceFor(1, 0);
    CHECK_EQUAL(queues[1].fair.queued, 2u);
    CHECK_EQUAL(queues[2].fair.queued, 1u);
    stopCores();
}

// Threads core 1 takes from core 2's three, whose two waiting threads have util and util_est set: core 1's cache
// {0, 1, 4, 5}, core 4 busy and cores 0 and 5 holding sleepers' util, faces the other, overloaded cache.
static unsigned movedByUtil(uint64_t sleepersUtil, uint64_t threadUtil, uint32_t threadEstimate) {
    startCores(TWO_CACHES);
    fill(4, 1);
    fill(2, 3);
    fill(3, 1);
    fill(6, 1);
    fill(7, 1);
    setPelt(4, NICE_0_WEIGHT, SCHED_CAPACITY_SCALE, SCHED_CAPACITY_SCALE);
    setPelt(0, 0, 0, sleepersUtil);
    setPelt(5, 0, 0, sleepersUtil);
    for (unsigned index = 1; index < 3; index++) {
        threads[2][index].fair.average.utilAvg = threadUtil;
        threads[2][index].fair.utilEst = threadEstimate;
    }
    balanceFor(1, 1);
    unsigned moved = queues[1].fair.queued;
    stopCores();
    return moved;
}

// Linux's migrate_util: an idle cache facing an overloaded one under another fills its room, its capacity less its
// util (sleepers' fading shares included), each thread counted by the larger of its util and util_est. Room 4096 -
// 3024 = 1072 takes one thread of 600; 4096 - 2796 = 1300 both; 1072 one of estimate 800 though its util is 300.
TEST(anIdleCacheFillsItsRoomByUtil) {
    CHECK_EQUAL(movedByUtil(1000, 600, 0), 1u);
    CHECK_EQUAL(movedByUtil(886, 600, 0), 2u);
    CHECK_EQUAL(movedByUtil(1000, 300, 800), 1u);
}

// Moving util, the queue with the most util gives (boosted by runnable, Linux's cpu_util_cfs_boost), not the most
// threads: core 2's three just woke, util and runnable 900, under core 3's two at a full 1024.
TEST(movingUtilTheBusiestQueueGives) {
    startCores(TWO_CACHES);
    fill(4, 1);
    fill(2, 3);
    fill(3, 2);
    fill(6, 1);
    fill(7, 1);
    setPelt(2, 3 * NICE_0_WEIGHT, 900, 900);
    balanceFor(1, 1);
    CHECK_EQUAL(queues[1].fair.queued, 1u);
    CHECK(threads[3][1].queue == &queues[1]);
    stopCores();
}

// With no wholly idle core in the group, its first idle thread balances, not its first core: core 4 beside busy core
// 0, not core 5 beside busy core 1.
TEST(withNoWhollyIdleCoreTheFirstIdleThreadBalances) {
    startCores(TWO_CACHES);
    fill(0, 1);
    fill(1, 1);
    fill(2, 3);
    fill(3, 1);
    fill(6, 1);
    fill(7, 1);
    balanceFor(5, 4);
    CHECK_EQUAL(queues[2].fair.queued, 3u);
    balanceFor(4, 4);
    CHECK_EQUAL(queues[4].fair.queued, 2u);
    stopCores();
}

// Once a level moved a thread here, the levels above wait for this core's next idle: their balance would be a busy
// core's (Linux's CPU_NOT_IDLE, its own roadmap line). Core 0 takes one of its sibling's two; the machine's level,
// which would take load from the other, overloaded cache (this one now fully busy), is left.
TEST(aMoveEndsTheIdleBalanceForTheLevelsAbove) {
    startCores(TWO_CACHES);
    fill(4, 2);
    fill(1, 1);
    fill(5, 1);
    fill(2, 3);
    fill(3, 1);
    fill(6, 1);
    fill(7, 1);
    balanceFor(0, 0);
    CHECK(pulledFrom(0, 4, 1));
    CHECK_EQUAL(queues[2].fair.queued, 3u);
    stopCores();
}

// Linux's continue_balancing: a core its group does not choose (core 4, beside wholly idle core 0) leaves the levels
// above untouched, their last balance and interval as they were.
TEST(aCoreNotChosenLeavesTheLevelsAbove) {
    startCores(TWO_CACHES);
    balanceFor(4, 4);
    CHECK_EQUAL(queues[4].balance.interval[SCHED_LEVEL_CACHE], 8u);
    CHECK_EQUAL(queues[4].balance.last[SCHED_LEVEL_MACHINE], 0ULL);
    CHECK_EQUAL(queues[4].balance.interval[SCHED_LEVEL_MACHINE], 0u);
    stopCores();
}
