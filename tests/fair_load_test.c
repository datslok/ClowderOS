// The fair queue's load tracking (sched/fair.h's fairLoadAt, fairMoveAsleep): a queue's averages against its threads'
// summed, as Linux defines them, through random runs; new threads' first util; threads moved, woken elsewhere and
// exited leaving; util_est's samples; the queue read as of now without its lock.
#include "lib/random.h"
#include "sched/fair.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

static constexpr uint64_t MS = 1'000'000;
static constexpr uint64_t START_NS = 7'000'000'000;
// A PELT period: 1024 units of 1024 ns.
static constexpr uint64_t PERIOD_NS = 1024 * 1024;
static constexpr uint32_t UNCHANGED = 0x80000000;

// A thread's average as of now, as its queue would bring it there.
static struct PeltAverage entityAt(const struct FairQueue *queue, const struct FairEntity *entity, uint64_t now) {
    struct PeltAverage average = entity->average;
    peltUpdateThread(&average, now, entity->onQueue, entity->onQueue && !entity->delayed, queue->current == entity,
                     entity->weight);
    return average;
}

// thread.c's pick and switch: the pick, and if another, the running thread put back and the pick set running.
static void switchTo(struct FairQueue *queue, uint64_t now) {
    struct FairEntity *previous = queue->current;
    struct FairEntity *next = fairPick(queue, now);
    if (next == previous) {
        return;
    }
    if (previous != nullptr) {
        fairPutPrevious(queue, now);
    }
    if (next != nullptr) {
        fairSetNext(queue, next, now);
    }
}

// The running thread sleeps, as thread.c's schedule: dequeued (or delayed), then the next picked.
static void sleepCurrent(struct FairQueue *queue, uint64_t now) {
    fairDequeue(queue, queue->current, true, now);
    switchTo(queue, now);
}

// entity alone on queue: queued and run for duration, then asleep.
static void runAlone(struct FairQueue *queue, struct FairEntity *entity, uint64_t *now, uint64_t duration) {
    fairEnqueue(queue, entity, false, *now);
    switchTo(queue, *now);
    *now += duration;
    sleepCurrent(queue, *now);
}

static bool near(uint64_t actual, uint64_t expected, uint64_t slack) {
    return actual + slack >= expected && actual <= expected + slack;
}

// The queue's load, runnable and util sums as of now against its attached threads' summed, each brought to now: Linux's
// definition (update_cfs_rq_load_avg: "the direct sum of all its entities (blocked and runnable) avg"). The sums, as an
// average is only worked out when a period ends, so a queue updated more often than a thread runs a period ahead of
// it. Off by the rounding of each thread's sums to its average when attached: an average's unit or two a thread.
static void checkSums(const struct FairQueue *queue, struct FairEntity *entities, unsigned count, uint64_t now) {
    uint64_t load = 0;
    uint64_t runnable = 0;
    uint64_t util = 0;
    for (unsigned i = 0; i < count; i++) {
        if (!entities[i].attached) {
            continue;
        }
        struct PeltAverage average = entityAt(queue, &entities[i], now);
        load += entities[i].weight * average.loadSum;
        runnable += average.runnableSum;
        util += average.utilSum;
    }
    struct FairLoad read = fairLoadAt(queue, now);
    uint64_t unit = peltDivider(&read.average);
    CHECK(near(read.average.loadSum, load, 2 * count * unit + load / 1000));
    CHECK(near(read.average.runnableSum, runnable, 2 * count * unit));
    CHECK(near(read.average.utilSum, util, 2 * count * unit));
}

// Random runs of six threads of mixed weights on one queue: sleeps (some delayed), wakes, preemptions, new threads,
// exits, at random times from 0 to 4 ms apart; the queue's averages read as of each moment, between events too.
TEST(aQueuesAveragesAreItsThreadsSummed) {
    static struct FairEntity entities[6];
    const int nices[COUNT(entities)] = {0, 0, -5, 5, -10, 19};
    struct FairQueue queue;
    fairQueueInit(&queue, fairBaseSlice(4, 0));
    struct Random random;
    const uint8_t seed[RANDOM_SEED_SIZE] = {41};
    randomSeed(&random, seed);
    for (unsigned i = 0; i < COUNT(entities); i++) {
        fairEntityInit(&entities[i], nices[i]);
    }
    uint64_t now = START_NS;
    for (unsigned step = 0; step < 6000; step++) {
        now += randomBelow(&random, 4 * MS);
        checkSums(&queue, entities, COUNT(entities), now);
        struct FairEntity *entity = &entities[randomBelow(&random, COUNT(entities))];
        uint32_t action = randomBelow(&random, 4);
        if (entity == queue.current && entity->onQueue && action == 0) {
            sleepCurrent(&queue, now);
        } else if (entity == queue.current && entity->onQueue && action == 1 && randomBelow(&random, 20) == 0) {
            // Exits, then comes back as a new thread.
            fairDequeue(&queue, entity, false, now);
            switchTo(&queue, now);
            fairEntityInit(entity, nices[entity - entities]);
            fairEnqueue(&queue, entity, true, now);
        } else if (!entity->onQueue || entity->delayed) {
            fairEnqueue(&queue, entity, false, now);
        }
        switchTo(&queue, now);
        checkSums(&queue, entities, COUNT(entities), now);
    }
}

// Linux's post_init_entity_util_avg on an idle core: half the unused capacity each, and load at the weight.
TEST(newThreadsStartAtHalfTheUnusedUtil) {
    struct FairQueue queue;
    fairQueueInit(&queue, fairBaseSlice(4, 0));
    struct FairEntity entities[4];
    const uint64_t utils[COUNT(entities)] = {512, 256, 128, 64};
    for (unsigned i = 0; i < COUNT(entities); i++) {
        fairEntityInit(&entities[i], i == 3 ? -5 : 0);
        fairEnqueue(&queue, &entities[i], true, START_NS);
        CHECK_EQUAL(entities[i].average.utilAvg, utils[i]);
        CHECK_EQUAL(entities[i].average.runnableAvg, utils[i]);
        CHECK_EQUAL(entities[i].average.loadAvg, (uint64_t)entities[i].weight);
        CHECK(entities[i].attached);
    }
    struct FairLoad read = fairLoadAt(&queue, START_NS);
    CHECK_EQUAL(read.average.utilAvg, 960ull);
    CHECK_EQUAL(read.average.loadAvg, 3 * 1024ull + entities[3].weight);
}

// A new thread's util is the queue's util per unit of load, times its weight, when under the cap.
TEST(aNewThreadsUtilFollowsTheQueuesUtilPerLoad) {
    struct FairQueue queue;
    fairQueueInit(&queue, fairBaseSlice(4, 0));
    queue.average = (struct PeltAverage){.utilAvg = 100, .loadAvg = 4095, .lastUpdate = START_NS};
    struct FairEntity entity;
    fairEntityInit(&entity, 0);
    fairEnqueue(&queue, &entity, true, START_NS);
    CHECK_EQUAL(entity.average.utilAvg, 100 * 1024 / 4096ull);
}

// A core already full gives a new thread no util: the cap is 0.
TEST(aNewThreadOnAFullCoreStartsWithNoUtil) {
    struct FairQueue queue;
    fairQueueInit(&queue, fairBaseSlice(4, 0));
    queue.average = (struct PeltAverage){.utilAvg = 1024, .loadAvg = 1024, .lastUpdate = START_NS};
    struct FairEntity entity;
    fairEntityInit(&entity, 0);
    fairEnqueue(&queue, &entity, true, START_NS);
    CHECK_EQUAL(entity.average.utilAvg, 0ull);
    CHECK_EQUAL(entity.average.loadAvg, 1024ull);
}

// Two threads sharing a queue 200 ms, one pulled to another queue: its average leaves the first and joins the second.
TEST(aPulledThreadsLoadMovesWithIt) {
    struct FairQueue from;
    struct FairQueue to;
    fairQueueInit(&from, fairBaseSlice(4, 0));
    fairQueueInit(&to, fairBaseSlice(4, 0));
    struct FairEntity entities[2];
    uint64_t now = START_NS;
    for (unsigned i = 0; i < COUNT(entities); i++) {
        fairEntityInit(&entities[i], 0);
        fairEnqueue(&from, &entities[i], true, now);
    }
    for (unsigned turn = 0; turn < 100; turn++) {
        switchTo(&from, now);
        now += 2 * MS;
        fairPutPrevious(&from, now);
    }
    struct FairEntity *moving = fairColdest(&from);
    struct FairEntity *staying = moving == &entities[0] ? &entities[1] : &entities[0];
    fairMigrate(&from, &to, moving, now);
    CHECK(moving->attached);
    struct FairLoad left = fairLoadAt(&from, now);
    struct FairLoad arrived = fairLoadAt(&to, now);
    struct PeltAverage stayed = entityAt(&from, staying, now);
    CHECK(near(left.average.loadAvg, stayed.loadAvg, 2));
    CHECK(near(left.average.utilAvg, stayed.utilAvg, 2));
    CHECK(near(arrived.average.loadAvg, moving->average.loadAvg, 2));
    CHECK(near(arrived.average.utilAvg, moving->average.utilAvg, 2));
    CHECK(near(arrived.average.runnableAvg, moving->average.runnableAvg, 2));
    // Both shared the core: about half its util each, a whole core's runnable.
    CHECK(near(arrived.average.utilAvg, 512, 30));
    CHECK(near(arrived.average.runnableAvg, 1024, 30));
    // Queued there two periods on, waiting: its load still a nice-0 thread's, worked out from the sums it came with.
    CHECK(near(fairLoadAt(&to, now + 2 * PERIOD_NS).average.loadAvg, 1024, 30));
}

// Linux's __update_sa: shares taken off a queue's sums may take more than the sum holds by rounding, so a sum is kept
// at least its average times the least divider; else the average would fall away at the next period's end.
TEST(takingASharesOffKeepsASumAtLeastItsAverageTimesTheLeastDivider) {
    struct FairQueue queue;
    fairQueueInit(&queue, fairBaseSlice(4, 0));
    queue.average = (struct PeltAverage){
        .lastUpdate = START_NS,
        .periodContrib = 1000,
        .utilAvg = 600,
        .utilSum = 600 * PELT_MIN_DIVIDER,
        .loadAvg = 600,
        .loadSum = 600 * PELT_MIN_DIVIDER,
        .runnableAvg = 600,
        .runnableSum = 600 * PELT_MIN_DIVIDER,
    };
    queue.removed = (struct FairRemoved){.load = 300, .runnable = 300, .util = 300};
    struct FairEntity entity;
    fairEntityInit(&entity, 0);
    fairEnqueue(&queue, &entity, false, START_NS);
    CHECK_EQUAL(queue.average.utilAvg, 300ull);
    CHECK_EQUAL(queue.average.utilSum, 300 * PELT_MIN_DIVIDER);
    // Plus the thread attached: a load sum of at least 1 (Linux's attach_entity_load_avg) times its weight.
    CHECK_EQUAL(queue.average.loadSum, 300ull * PELT_MIN_DIVIDER + entity.weight);
    CHECK_EQUAL(queue.average.runnableSum, 300ull * PELT_MIN_DIVIDER);
}

// A thread run 100 ms, asleep, woken onto another queue: gone from the old one's average at once for readers, and
// from its sums at its next event; aged to now, not to the old queue's last event.
TEST(aThreadWokenElsewhereLeavesItsOldQueue) {
    struct FairQueue from;
    struct FairQueue to;
    fairQueueInit(&from, fairBaseSlice(4, 0));
    fairQueueInit(&to, fairBaseSlice(4, 0));
    struct FairEntity entity;
    fairEntityInit(&entity, 0);
    uint64_t now = START_NS;
    fairEnqueue(&from, &entity, true, now);
    switchTo(&from, now);
    now += 100 * MS;
    sleepCurrent(&from, now);
    uint64_t utilAsleep = fairLoadAt(&from, now).average.utilAvg;
    CHECK(utilAsleep > 900);
    // 32 periods asleep halve it.
    now += 32 * PERIOD_NS;
    CHECK(near(fairLoadAt(&from, now).average.utilAvg, utilAsleep / 2, 8));
    fairMoveAsleep(&from, &entity, now);
    CHECK(!entity.attached);
    CHECK(near(entity.average.utilAvg, utilAsleep / 2, 8));
    struct FairLoad left = fairLoadAt(&from, now);
    CHECK(left.average.utilAvg <= 2);
    CHECK(left.average.loadAvg <= 2);
    CHECK(left.average.runnableAvg <= 2);
    fairEnqueue(&to, &entity, false, now);
    CHECK(near(fairLoadAt(&to, now).average.utilAvg, utilAsleep / 2, 8));
    // The old queue's next event takes the removed sums off for good.
    struct FairEntity other;
    fairEntityInit(&other, 0);
    fairEnqueue(&from, &other, false, now + MS);
    CHECK_EQUAL(from.removed.load + from.removed.runnable + from.removed.util, 0ull);
    CHECK(from.average.utilAvg <= 2);
    CHECK(from.average.loadAvg <= 2);
}

// The old queue moved on after the sleeper left (another thread ran there): what is taken off is the sleeper's share
// as it now stands in the queue's sums, aged to the queue's last event, not as it was when it slept.
TEST(aThreadWokenElsewhereIsTakenOffAsItStandsInItsQueue) {
    struct FairQueue from;
    struct FairQueue to;
    fairQueueInit(&from, fairBaseSlice(4, 0));
    fairQueueInit(&to, fairBaseSlice(4, 0));
    struct FairEntity sleeper;
    struct FairEntity other;
    fairEntityInit(&sleeper, 0);
    fairEntityInit(&other, 0);
    uint64_t now = START_NS;
    runAlone(&from, &sleeper, &now, 100 * MS);
    now += MS;
    fairEnqueue(&from, &other, false, now);
    switchTo(&from, now);
    now += 64 * PERIOD_NS;
    fairPutPrevious(&from, now);
    struct PeltAverage stays = entityAt(&from, &other, now);
    fairMoveAsleep(&from, &sleeper, now + MS);
    struct FairLoad left = fairLoadAt(&from, now + MS);
    struct PeltAverage staysLater = entityAt(&from, &other, now + MS);
    CHECK(near(left.average.utilAvg, staysLater.utilAvg, 4));
    CHECK(near(left.average.loadAvg, staysLater.loadAvg, 4));
    CHECK(stays.utilAvg > 600);
}

// An exiting thread is dequeued as a move: its average leaves the queue's at once.
TEST(anExitedThreadsLoadLeavesItsQueue) {
    struct FairQueue queue;
    fairQueueInit(&queue, fairBaseSlice(4, 0));
    struct FairEntity entity;
    fairEntityInit(&entity, 0);
    uint64_t now = START_NS;
    fairEnqueue(&queue, &entity, true, now);
    switchTo(&queue, now);
    now += 50 * MS;
    fairDequeue(&queue, &entity, false, now);
    switchTo(&queue, now);
    CHECK(!entity.attached);
    struct FairLoad read = fairLoadAt(&queue, now);
    CHECK(read.average.utilAvg <= 2);
    CHECK(read.average.loadAvg <= 2);
}

// A thread asleep but kept queued owing time (delayed) is still load, no longer runnable: Linux's se_runnable.
TEST(aDelayedThreadIsLoadButNotRunnable) {
    struct FairQueue queue;
    fairQueueInit(&queue, fairBaseSlice(4, 0));
    struct FairEntity hog;
    struct FairEntity other;
    fairEntityInit(&hog, 0);
    fairEntityInit(&other, 0);
    uint64_t now = START_NS;
    fairEnqueue(&queue, &hog, false, now);
    fairEnqueue(&queue, &other, false, now);
    fairSetNext(&queue, &hog, now);
    now += 20 * MS;
    CHECK(!fairDequeue(&queue, &hog, true, now));
    CHECK(hog.delayed);
    fairPutPrevious(&queue, now);
    fairSetNext(&queue, &other, now);
    struct PeltAverage before = hog.average;
    now += 64 * MS;
    struct PeltAverage after = entityAt(&queue, &hog, now);
    // Queued throughout, so its load holds; not runnable, so its runnable quarters in 64 ms.
    CHECK(after.loadAvg >= before.loadAvg);
    CHECK(near(after.runnableAvg, before.runnableAvg / 4, 8));
    struct FairLoad read = fairLoadAt(&queue, now);
    CHECK_EQUAL(read.weights, 2048ull);
    CHECK_EQUAL(read.runnable, 1u);
    CHECK(read.running);
}

// A queue's averages read without its lock are the ones it would reach itself: its own update at the same moment.
TEST(aQueueReadAsOfNowMatchesItsNextUpdate) {
    struct FairQueue queue;
    fairQueueInit(&queue, fairBaseSlice(4, 0));
    struct FairEntity entities[3];
    uint64_t now = START_NS;
    for (unsigned i = 0; i < COUNT(entities); i++) {
        fairEntityInit(&entities[i], (int)i * 3);
        fairEnqueue(&queue, &entities[i], true, now);
    }
    switchTo(&queue, now);
    now += 7 * MS + 333;
    struct FairLoad read = fairLoadAt(&queue, now);
    fairPutPrevious(&queue, now);
    CHECK_EQUAL(read.average.loadAvg, queue.average.loadAvg);
    CHECK_EQUAL(read.average.runnableAvg, queue.average.runnableAvg);
    CHECK_EQUAL(read.average.utilAvg, queue.average.utilAvg);
    CHECK_EQUAL(read.average.loadSum, queue.average.loadSum);
    CHECK_EQUAL(read.average.lastUpdate, queue.average.lastUpdate);
}

// A thread as it sleeps with util set by hand and its estimate est (UTIL_AVG_UNCHANGED clear: its util changed since
// the last sample); returns the new estimate, its flag checked set and taken off.
static uint32_t sampleAt(uint32_t est, uint64_t util, uint64_t runnable) {
    struct FairQueue queue;
    fairQueueInit(&queue, fairBaseSlice(4, 0));
    struct FairEntity entity;
    fairEntityInit(&entity, 0);
    fairEnqueue(&queue, &entity, false, START_NS);
    fairSetNext(&queue, &entity, START_NS);
    entity.average.utilAvg = util;
    entity.average.runnableAvg = runnable;
    entity.utilEst = est;
    // At the same moment: no period ends, the averages stay as set.
    CHECK(fairDequeue(&queue, &entity, true, START_NS));
    CHECK((entity.utilEst & UNCHANGED) != 0);
    return entity.utilEst & ~UNCHANGED;
}

// Linux's util_est_update: rises whole, drops a quarter of the way, nothing within 1% (UTIL_EST_MARGIN, 10) or when
// the thread waited for more time than it ran.
TEST(utilEstRisesWholeAndDropsAQuarterAtATime) {
    CHECK_EQUAL(sampleAt(0, 300, 300), 300u);
    CHECK_EQUAL(sampleAt(200, 300, 300), 300u);
    CHECK_EQUAL(sampleAt(800, 400, 400), 700u);
    CHECK_EQUAL(sampleAt(800, 400, 410), 700u);
    CHECK_EQUAL(sampleAt(800, 791, 791), 800u);
    CHECK_EQUAL(sampleAt(800, 790, 790), 797u);
    CHECK_EQUAL(sampleAt(800, 400, 411), 800u);
}

// No sample while util has not changed since the last: a thread sleeping again within a period keeps its estimate.
TEST(utilEstSkipsASleepWithUtilUnchanged) {
    struct FairQueue queue;
    fairQueueInit(&queue, fairBaseSlice(4, 0));
    struct FairEntity entity;
    fairEntityInit(&entity, 0);
    uint64_t now = START_NS;
    runAlone(&queue, &entity, &now, 50 * MS);
    uint32_t estimate = entity.utilEst;
    CHECK((estimate & UNCHANGED) != 0);
    CHECK_EQUAL(estimate & ~UNCHANGED, (uint32_t)entity.average.utilAvg);
    // Run to short of the period's end (the unit under way not reaching it either): util unchanged, so the estimate
    // stays though util is set below it.
    // Runnable lowered with it, or the waiting rule would skip the sample anyway.
    uint64_t lowered = entity.average.utilAvg - 100;
    entity.average.utilAvg = lowered;
    entity.average.runnableAvg = lowered;
    runAlone(&queue, &entity, &now, (1022 - entity.average.periodContrib) * 1024);
    CHECK_EQUAL(entity.average.utilAvg, lowered);
    CHECK_EQUAL(entity.utilEst, estimate);
    // 100 ms asleep and 2 ms run: util has changed, a drop sampled.
    now += 100 * MS;
    runAlone(&queue, &entity, &now, 2 * MS);
    CHECK((entity.utilEst & ~UNCHANGED) < (estimate & ~UNCHANGED));
}

// The queue's util_est is its runnable threads' summed: added when queued, taken off at a sleep, delayed or not.
TEST(aQueuesUtilEstSumsItsRunnableThreads) {
    struct FairQueue queue;
    fairQueueInit(&queue, fairBaseSlice(4, 0));
    struct FairEntity hog;
    struct FairEntity other;
    fairEntityInit(&hog, 0);
    fairEntityInit(&other, 0);
    hog.utilEst = 300 | UNCHANGED;
    other.utilEst = 200;
    uint64_t now = START_NS;
    fairEnqueue(&queue, &hog, false, now);
    fairEnqueue(&queue, &other, false, now);
    CHECK_EQUAL(fairLoadAt(&queue, now).utilEst, 500u);
    fairSetNext(&queue, &hog, now);
    now += 20 * MS;
    CHECK(!fairDequeue(&queue, &hog, true, now));
    CHECK_EQUAL(fairLoadAt(&queue, now).utilEst, 200u);
    // Sampled as it was delayed: 20 ms run alone lifted its util past 300, taken whole.
    CHECK(hog.average.utilAvg > 300);
    CHECK_EQUAL(hog.utilEst, (uint32_t)hog.average.utilAvg | UNCHANGED);
    // Woken while delayed: counted again, at its new estimate.
    fairEnqueue(&queue, &hog, false, now);
    CHECK_EQUAL(fairLoadAt(&queue, now).utilEst, 200 + (hog.utilEst & ~UNCHANGED));
}

// A delayed thread leaves at last when picked: its estimate, already off the queue's sum, is not taken off again.
TEST(aDelayedThreadLeavingAtLastTakesNoUtilEstOffAgain) {
    struct FairQueue queue;
    fairQueueInit(&queue, fairBaseSlice(4, 0));
    struct FairEntity hog;
    struct FairEntity other;
    fairEntityInit(&hog, 0);
    fairEntityInit(&other, 0);
    hog.utilEst = 300 | UNCHANGED;
    other.utilEst = 200 | UNCHANGED;
    uint64_t now = START_NS;
    fairEnqueue(&queue, &hog, false, now);
    fairEnqueue(&queue, &other, false, now);
    fairSetNext(&queue, &hog, now);
    now += 20 * MS;
    CHECK(!fairDequeue(&queue, &hog, true, now));
    fairPutPrevious(&queue, now);
    fairSetNext(&queue, &other, now);
    now += 40 * MS;
    fairPutPrevious(&queue, now);
    // The hog is owed time again: the pick meets it delayed and lets it leave.
    CHECK(fairPick(&queue, now) == &other);
    CHECK(!hog.onQueue);
    CHECK_EQUAL(fairLoadAt(&queue, now).utilEst, 200u);
}

// Linux's cpu_util for balancing: the larger of util and the runnable threads' util_est, and of runnable when boosted
// (cpu_util_cfs_boost), at most a core's capacity.
TEST(aCoresUtilForBalancingIsItsLargestMeasureUpToACore) {
    struct FairLoad load = {.average = {.utilAvg = 300, .runnableAvg = 700}, .utilEst = 500};
    CHECK_EQUAL(fairCoreUtil(&load, false), 500ull);
    CHECK_EQUAL(fairCoreUtil(&load, true), 700ull);
    load.utilEst = 100;
    CHECK_EQUAL(fairCoreUtil(&load, false), 300ull);
    load.average.runnableAvg = 1500;
    CHECK_EQUAL(fairCoreUtil(&load, true), 1024ull);
    load.average.utilAvg = 1100;
    CHECK_EQUAL(fairCoreUtil(&load, false), 1024ull);
}

// Linux's task_util_est: the larger of a thread's util and its util_est, the sample's flag left out.
TEST(aThreadsUtilForBalancingIsTheLargerOfUtilAndItsEstimate) {
    struct FairEntity entity = {.average = {.utilAvg = 300}, .utilEst = 500 | UNCHANGED};
    CHECK_EQUAL(fairThreadUtil(&entity), 500ull);
    entity.utilEst = 100;
    CHECK_EQUAL(fairThreadUtil(&entity), 300ull);
}
