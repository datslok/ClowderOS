// EEVDF's queue (sched/fair.h) driven by hand with a fake clock: weights, V and lag, eligibility, the pick against a
// brute-force one, the augmented tree, placement, delayed dequeue, the protected slice, and the paper's lag bound.
#include "lib/random.h"
#include "sched/fair.h"
#include "test.h"

#include <string.h>

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

static constexpr uint64_t US = 1'000;
static constexpr uint64_t MS = 1'000'000;

static struct FairEntity *entityOf(const struct RbNode *node) {
    return RB_ENTRY(node, struct FairEntity, node);
}

static bool before(uint64_t a, uint64_t b) {
    return (int64_t)(a - b) < 0;
}

// v0 moved by delta and every key with it, as the queue moves it: v0 may sit anywhere near V, and no answer may depend
// on where.
static void moveZero(struct FairQueue *queue, int64_t delta) {
    queue->weightedKeys -= (int64_t)queue->weights * delta;
    queue->zeroVruntime += delta;
}

// entity runs from *now for duration, then stops; the clock moves on.
static void run(struct FairQueue *queue, struct FairEntity *entity, uint64_t *now, uint64_t duration) {
    fairSetNext(queue, entity, *now);
    *now += duration;
    fairPutPrevious(queue, *now);
}

// Every queued thread's (v - v0) and weight summed, the running one's included, counted from the entities.
static void sums(const struct FairQueue *queue, __int128 *keys, __int128 *weights) {
    *keys = 0;
    *weights = 0;
    for (struct RbNode *node = rbFirst(&queue->tree); node != nullptr; node = rbNext(node)) {
        *keys += (__int128)(int64_t)(entityOf(node)->vruntime - queue->zeroVruntime) * entityOf(node)->weight;
        *weights += entityOf(node)->weight;
    }
    const struct FairEntity *current = queue->current;
    if (current != nullptr && current->onQueue) {
        *keys += (__int128)(int64_t)(current->vruntime - queue->zeroVruntime) * current->weight;
        *weights += current->weight;
    }
}

// What entity is owed in real nanoseconds, w (V - v) / 1024, from the exact V.
static double realLag(const struct FairQueue *queue, const struct FairEntity *entity) {
    __int128 keys;
    __int128 weights;
    sums(queue, &keys, &weights);
    double average = (double)keys / (double)weights;
    double key = (double)(int64_t)(entity->vruntime - queue->zeroVruntime);
    return (average - key) * entity->weight / NICE_0_WEIGHT;
}

// Owed time by the definition, lag >= 0, as the sum of w_j (v_j - v_i) over every queued thread: no v0, no division.
static bool eligibleByDefinition(const struct FairQueue *queue, const struct FairEntity *entity) {
    __int128 sum = 0;
    for (struct RbNode *node = rbFirst(&queue->tree); node != nullptr; node = rbNext(node)) {
        sum += (__int128)(int64_t)(entityOf(node)->vruntime - entity->vruntime) * entityOf(node)->weight;
    }
    const struct FairEntity *current = queue->current;
    if (current != nullptr && current->onQueue) {
        sum += (__int128)(int64_t)(current->vruntime - entity->vruntime) * current->weight;
    }
    return sum >= 0;
}

// The subtree's smallest v and slice and largest slice, recomputed; each node's kept values checked against them, and
// the deadlines in order.
static void checkBelow(const struct RbNode *node, uint64_t *minVruntime, uint64_t *minSlice, uint64_t *maxSlice) {
    const struct FairEntity *entity = entityOf(node);
    *minVruntime = entity->vruntime;
    *minSlice = entity->slice;
    *maxSlice = entity->slice;
    const struct RbNode *children[] = {node->left, node->right};
    for (unsigned side = 0; side < COUNT(children); side++) {
        if (children[side] == nullptr) {
            continue;
        }
        uint64_t childVruntime;
        uint64_t childMin;
        uint64_t childMax;
        checkBelow(children[side], &childVruntime, &childMin, &childMax);
        *minVruntime = before(childVruntime, *minVruntime) ? childVruntime : *minVruntime;
        *minSlice = childMin < *minSlice ? childMin : *minSlice;
        *maxSlice = childMax > *maxSlice ? childMax : *maxSlice;
    }
    CHECK_EQUAL(entity->minVruntime, *minVruntime);
    CHECK_EQUAL(entity->minSlice, *minSlice);
    CHECK_EQUAL(entity->maxSlice, *maxSlice);
}

// The tree's kept values and the queue's sums, against the entities themselves.
static void checkTree(const struct FairQueue *queue) {
    if (queue->tree.root != nullptr) {
        uint64_t minVruntime;
        uint64_t minSlice;
        uint64_t maxSlice;
        checkBelow(queue->tree.root, &minVruntime, &minSlice, &maxSlice);
    }
    int64_t keys = 0;
    uint64_t weights = 0;
    const struct FairEntity *previous = nullptr;
    for (struct RbNode *node = rbFirst(&queue->tree); node != nullptr; node = rbNext(node)) {
        keys += (int64_t)(entityOf(node)->vruntime - queue->zeroVruntime) * entityOf(node)->weight;
        weights += entityOf(node)->weight;
        CHECK(previous == nullptr || !before(entityOf(node)->deadline, previous->deadline));
        previous = entityOf(node);
    }
    CHECK_EQUAL(queue->weightedKeys, keys);
    CHECK_EQUAL(queue->weights, weights);
}

// A thread's place costs what the docs say (docs/architecture/sched.md).
TEST(anEntityTakes136Bytes) {
    CHECK_EQUAL(sizeof(struct FairEntity), 136ULL);
}

TEST(weightsFollowLinuxsTableByNice) {
    struct FairEntity entity;
    const struct {
        int nice;
        uint32_t weight;
    } cases[] = {{0, 1024}, {-20, 88761}, {19, 15}, {5, 335}, {-1, 1277}, {1, 820}, {-30, 88761}, {40, 15}};
    for (unsigned index = 0; index < COUNT(cases); index++) {
        fairEntityInit(&entity, cases[index].nice);
        CHECK_EQUAL(entity.weight, cases[index].weight);
        CHECK_EQUAL(entity.slice, BASE_SLICE_NS);
        CHECK(!entity.onQueue);
    }
    fairEntitySetIdlePolicy(&entity);
    CHECK_EQUAL(entity.weight, 3U);
}

// delta x 1024 / weight for every nice and SCHED_IDLE, off by at most 1 / the inverse weight relative (2^32 / w is
// rounded to a whole number, 1 / 48388 at worst) and a nanosecond, as Linux's.
TEST(virtualTimeIsRealTimeScaledByWeight) {
    struct FairEntity entity;
    const uint64_t deltas[] = {1, 999, 700 * US, 3 * MS, 1'000 * MS};
    for (int nice = NICE_MIN; nice <= NICE_MAX + 1; nice++) {
        fairEntityInit(&entity, nice);
        if (nice > NICE_MAX) {
            fairEntitySetIdlePolicy(&entity);
        }
        for (unsigned index = 0; index < COUNT(deltas); index++) {
            uint64_t exact = (uint64_t)((unsigned __int128)deltas[index] * NICE_0_WEIGHT / entity.weight);
            uint64_t got = fairVirtualTime(&entity, deltas[index]);
            uint64_t error = exact / entity.inverseWeight + 1;
            CHECK(got <= exact + error && got + error >= exact);
        }
    }
    fairEntityInit(&entity, 0);
    CHECK_EQUAL(fairVirtualTime(&entity, 123'456'789), 123'456'789ULL);
}

TEST(baseSliceGrowsWithTheLogOfCoresUpToEight) {
    CHECK_EQUAL(fairBaseSlice(0, 0), 700 * US);
    CHECK_EQUAL(fairBaseSlice(1, 0), 700 * US);
    CHECK_EQUAL(fairBaseSlice(2, 0), 1'400 * US);
    CHECK_EQUAL(fairBaseSlice(4, 0), 2'100 * US);
    CHECK_EQUAL(fairBaseSlice(7, 0), 2'100 * US);
    CHECK_EQUAL(fairBaseSlice(8, 0), 2'800 * US);
    CHECK_EQUAL(fairBaseSlice(16, 0), 2'800 * US);
}

// As a value written to Linux's debugfs base_slice_ns: used as given, not scaled by the cores.
TEST(aBaseSliceSetIsUsedAsGivenWhateverTheCores) {
    CHECK_EQUAL(fairBaseSlice(1, 3'000 * US), 3'000 * US);
    CHECK_EQUAL(fairBaseSlice(4, 3'000 * US), 3'000 * US);
    CHECK_EQUAL(fairBaseSlice(16, 100 * US), 100 * US);
}

TEST(askedSlicesAreClampedAsLinuxDoes) {
    struct FairEntity entity;
    fairEntityInit(&entity, 0);
    fairEntitySetSlice(&entity, 50 * US);
    CHECK_EQUAL(entity.slice, SLICE_MIN_NS);
    CHECK(entity.customSlice);
    fairEntitySetSlice(&entity, 200 * MS);
    CHECK_EQUAL(entity.slice, SLICE_MAX_NS);
    fairEntitySetSlice(&entity, 3 * MS);
    CHECK_EQUAL(entity.slice, 3 * MS);
    fairEntitySetSlice(&entity, 0);
    CHECK_EQUAL(entity.slice, BASE_SLICE_NS);
    CHECK(!entity.customSlice);
}

// A new thread joins at V, lag 0, its deadline half a slice on: the others are on average halfway through theirs.
TEST(aNewThreadStartsAtVWithHalfASlice) {
    struct FairQueue queue;
    fairQueueInit(&queue, BASE_SLICE_NS);
    struct FairEntity first;
    struct FairEntity second;
    fairEntityInit(&first, 0);
    fairEntityInit(&second, -5);
    uint64_t now = 0;
    fairEnqueue(&queue, &first, true, now);
    CHECK_EQUAL(first.deadline - first.vruntime, BASE_SLICE_NS / 2);
    run(&queue, &first, &now, 3 * MS);
    uint64_t average = fairAverage(&queue);
    fairEnqueue(&queue, &second, true, now);
    CHECK_EQUAL(second.vruntime, average);
    CHECK_EQUAL(second.deadline - second.vruntime, fairVirtualTime(&second, BASE_SLICE_NS) / 2);
    CHECK_EQUAL(queue.queued, 2U);
    CHECK_EQUAL(queue.runnable, 2U);
    checkTree(&queue);
}

// Fair schedulers conserve lag: the weighted lags sum to zero, to within V's rounding (less than one virtual
// nanosecond per unit of weight).
TEST(lagsSumToZero) {
    struct FairQueue queue;
    fairQueueInit(&queue, BASE_SLICE_NS);
    struct FairEntity entities[5];
    const int nices[] = {0, -7, 3, 12, -20};
    uint64_t now = 0;
    for (unsigned index = 0; index < COUNT(entities); index++) {
        fairEntityInit(&entities[index], nices[index]);
        fairEnqueue(&queue, &entities[index], true, now);
        run(&queue, &entities[index], &now, (index + 1) * 731 * US);
    }
    fairSetNext(&queue, &entities[2], now);
    now += 123 * US;
    fairUpdateCurrent(&queue, now);
    uint64_t average = fairAverage(&queue);
    __int128 sum = 0;
    uint64_t weights = 0;
    for (unsigned index = 0; index < COUNT(entities); index++) {
        sum += (__int128)(int64_t)(average - entities[index].vruntime) * entities[index].weight;
        weights += entities[index].weight;
    }
    CHECK(sum <= 0 && sum > -(__int128)weights);
}

// Three threads of one weight at V - 1, V and V + 1, V exact: the two at or behind it are owed time, the one past it
// is not; V reads as the middle one's v.
TEST(aThreadAtVIsEligibleAndOneNanosecondPastIsNot) {
    struct FairQueue queue;
    fairQueueInit(&queue, BASE_SLICE_NS);
    struct FairEntity behind;
    struct FairEntity at;
    struct FairEntity past;
    fairEntityInit(&behind, 0);
    fairEntityInit(&at, 0);
    fairEntityInit(&past, 0);
    uint64_t now = 0;
    fairEnqueue(&queue, &behind, true, now);
    fairEnqueue(&queue, &at, true, now);
    fairEnqueue(&queue, &past, true, now);
    run(&queue, &past, &now, 2);
    run(&queue, &at, &now, 1);
    CHECK(fairEligible(&queue, &behind));
    CHECK(fairEligible(&queue, &at));
    CHECK(!fairEligible(&queue, &past));
    CHECK_EQUAL(fairAverage(&queue), at.vruntime);
    checkTree(&queue);
}

// V halfway between two threads reads rounded down, so the one behind stays eligible and the one ahead does not; also
// with v0 past V, where the sum is negative and a division would round up.
TEST(aFractionalVRoundsDown) {
    struct FairQueue queue;
    fairQueueInit(&queue, BASE_SLICE_NS);
    struct FairEntity behind;
    struct FairEntity ahead;
    fairEntityInit(&behind, 0);
    fairEntityInit(&ahead, 0);
    uint64_t now = 0;
    fairEnqueue(&queue, &behind, true, now);
    fairEnqueue(&queue, &ahead, true, now);
    run(&queue, &ahead, &now, 1);
    CHECK_EQUAL(fairAverage(&queue), behind.vruntime);
    CHECK(fairEligible(&queue, &behind));
    CHECK(!fairEligible(&queue, &ahead));
    moveZero(&queue, 1);
    CHECK_EQUAL(fairAverage(&queue), behind.vruntime);
}

// The running thread is out of the tree but counts in V: one run ahead while the other waits, v0 left behind both.
TEST(theRunningThreadCountsInV) {
    struct FairQueue queue;
    fairQueueInit(&queue, BASE_SLICE_NS);
    struct FairEntity waiting;
    struct FairEntity running;
    fairEntityInit(&waiting, 0);
    fairEntityInit(&running, 0);
    fairEnqueue(&queue, &waiting, true, 0);
    fairEnqueue(&queue, &running, true, 0);
    fairSetNext(&queue, &running, 0);
    fairUpdateCurrent(&queue, 300 * US);
    moveZero(&queue, -(int64_t)(1 * MS));
    CHECK(fairEligible(&queue, &waiting));
    CHECK(!fairEligible(&queue, &running));
    CHECK_EQUAL(fairAverage(&queue), waiting.vruntime + 150 * US);
}

// The running thread's v grows by its run time x 1024 / its weight, and its run time by the time.
TEST(theRunningThreadsVGrowsByItsWeightedTime) {
    struct FairQueue queue;
    fairQueueInit(&queue, BASE_SLICE_NS);
    struct FairEntity heavy;
    fairEntityInit(&heavy, -5);
    fairEnqueue(&queue, &heavy, true, 0);
    uint64_t start = heavy.vruntime;
    fairSetNext(&queue, &heavy, 0);
    fairUpdateCurrent(&queue, 1 * MS);
    CHECK_EQUAL(heavy.vruntime - start, fairVirtualTime(&heavy, 1 * MS));
    CHECK_EQUAL(heavy.sumExecRuntime, 1 * MS);
}

// The comparison sum >= key x weights in 128 bits: a product past 64 bits would wrap and answer wrongly.
TEST(eligibilityHoldsPastSixtyFourBits) {
    struct FairQueue queue;
    fairQueueInit(&queue, BASE_SLICE_NS);
    queue.zeroVruntime = 0;
    queue.weights = 1ULL << 40;
    queue.weightedKeys = 0;
    struct FairEntity entity;
    fairEntityInit(&entity, 0);
    // 15 x 2^20 x 2^40 = 2^64 - 2^60, which wraps to -2^60 in 64 bits.
    entity.vruntime = 15ULL << 20;
    CHECK(!fairEligible(&queue, &entity));
    entity.vruntime = -(15ULL << 20);
    CHECK(fairEligible(&queue, &entity));
}

// A thread with nothing else queued runs on: no slice's end asks for another, while its deadlines move on.
TEST(aLoneThreadIsNeverAskedToStop) {
    struct FairQueue queue;
    fairQueueInit(&queue, BASE_SLICE_NS);
    struct FairEntity alone;
    fairEntityInit(&alone, 0);
    fairEnqueue(&queue, &alone, true, 0);
    fairSetNext(&queue, &alone, 0);
    uint64_t firstDeadline = alone.deadline;
    for (uint64_t now = 1 * MS; now <= 10 * MS; now += 1 * MS) {
        CHECK(!fairUpdateCurrent(&queue, now));
    }
    CHECK(before(firstDeadline, alone.deadline));
    CHECK_EQUAL(alone.sumExecRuntime, 10 * MS);
    CHECK_EQUAL(fairPick(&queue, 10 * MS), &alone);
}

// RUN_TO_PARITY: with another thread waiting, the running one keeps the core to its deadline, then is asked to stop.
TEST(theRunningThreadKeepsItsSliceToItsDeadline) {
    struct FairQueue queue;
    fairQueueInit(&queue, BASE_SLICE_NS);
    struct FairEntity running;
    struct FairEntity waiting;
    fairEntityInit(&running, 0);
    fairEntityInit(&waiting, 0);
    fairEnqueue(&queue, &running, true, 0);
    fairEnqueue(&queue, &waiting, true, 0);
    fairSetNext(&queue, &running, 0);
    CHECK(!fairUpdateCurrent(&queue, 200 * US));
    CHECK(!fairUpdateCurrent(&queue, 340 * US));
    CHECK(fairUpdateCurrent(&queue, 360 * US));
    fairPutPrevious(&queue, 360 * US);
    CHECK_EQUAL(fairPick(&queue, 360 * US), &waiting);
}

// PREEMPT_SHORT: a waiting thread with a shorter slice ends the running one's protection where it stops being owed.
TEST(aShorterSliceWaitingCutsTheProtection) {
    struct FairQueue queue;
    fairQueueInit(&queue, BASE_SLICE_NS);
    struct FairEntity running;
    struct FairEntity shortSlice;
    fairEntityInit(&running, 0);
    fairEntityInit(&shortSlice, 0);
    fairEntitySetSlice(&shortSlice, SLICE_MIN_NS);
    fairEnqueue(&queue, &running, true, 0);
    fairEnqueue(&queue, &shortSlice, true, 0);
    fairSetNext(&queue, &running, 0);
    CHECK(fairUpdateCurrent(&queue, 1));
}

// sched_yield: the rest of the slice given up, v moved to the deadline, a new deadline a slice on.
TEST(yieldGivesUpTheRestOfTheSlice) {
    struct FairQueue queue;
    fairQueueInit(&queue, BASE_SLICE_NS);
    struct FairEntity yielding;
    struct FairEntity other;
    fairEntityInit(&yielding, 0);
    fairEntityInit(&other, 0);
    fairEnqueue(&queue, &yielding, true, 0);
    fairEnqueue(&queue, &other, true, 0);
    fairSetNext(&queue, &yielding, 0);
    uint64_t deadline = yielding.deadline;
    fairYield(&queue, 0);
    CHECK_EQUAL(yielding.vruntime, deadline);
    CHECK_EQUAL(yielding.deadline, deadline + BASE_SLICE_NS);
    fairPutPrevious(&queue, 0);
    CHECK_EQUAL(fairPick(&queue, 0), &other);
}

// Three threads, one run ahead, then the one owed most sleeps and wakes later: it comes back owed the same, though
// joining moves V (placement inflates its lag by (W + w) / W first).
TEST(aWokenThreadKeepsItsLag) {
    struct FairQueue queue;
    fairQueueInit(&queue, BASE_SLICE_NS);
    struct FairEntity sleeper;
    struct FairEntity first;
    struct FairEntity second;
    fairEntityInit(&sleeper, -5);
    fairEntityInit(&first, 0);
    fairEntityInit(&second, 3);
    uint64_t now = 0;
    fairEnqueue(&queue, &sleeper, true, now);
    fairEnqueue(&queue, &first, true, now);
    fairEnqueue(&queue, &second, true, now);
    run(&queue, &first, &now, 600 * US);
    double owed = realLag(&queue, &sleeper);
    CHECK(owed > 100'000);
    CHECK(fairDequeue(&queue, &sleeper, true, now));
    CHECK(!sleeper.onQueue);
    run(&queue, &second, &now, 2 * MS);
    run(&queue, &first, &now, 1 * MS);
    fairEnqueue(&queue, &sleeper, false, now);
    double after = realLag(&queue, &sleeper);
    CHECK(after > owed - 2 && after < owed + 2);
    checkTree(&queue);
}

// What a thread takes to sleep is clamped to the largest queued slice plus a tick, in its virtual time.
TEST(sleepingLagIsClampedToTheLargestSliceAndATick) {
    struct FairQueue queue;
    fairQueueInit(&queue, BASE_SLICE_NS);
    struct FairEntity sleeper;
    struct FairEntity hog;
    struct FairEntity longSlice;
    fairEntityInit(&sleeper, 0);
    fairEntityInit(&hog, 0);
    fairEntityInit(&longSlice, 0);
    fairEntitySetSlice(&longSlice, 3 * MS);
    uint64_t now = 0;
    fairEnqueue(&queue, &sleeper, true, now);
    fairEnqueue(&queue, &hog, true, now);
    fairEnqueue(&queue, &longSlice, true, now);
    run(&queue, &hog, &now, 100 * MS);
    CHECK(fairDequeue(&queue, &sleeper, true, now));
    CHECK_EQUAL(sleeper.vlag, (int64_t)(3 * MS + LAG_TICK_NS));
}

// A thread sleeping while owed time leaves at once; one sleeping while owing stays queued and delayed (it cannot wipe
// its debt by a short sleep) until the pick reaches it, which then takes it off and picks again. The queue's load,
// Linux's cfs_rq->load, counts it until then.
TEST(aThreadSleepingWhileOwingStaysQueuedUntilPicked) {
    struct FairQueue queue;
    fairQueueInit(&queue, BASE_SLICE_NS);
    struct FairEntity owing;
    struct FairEntity other;
    fairEntityInit(&owing, 0);
    fairEntityInit(&other, 5);
    uint64_t now = 0;
    fairEnqueue(&queue, &owing, true, now);
    fairEnqueue(&queue, &other, true, now);
    CHECK_EQUAL(queue.load, (uint64_t)owing.weight + other.weight);
    fairSetNext(&queue, &owing, now);
    now += 1 * MS;
    CHECK(!fairDequeue(&queue, &owing, true, now));
    CHECK(owing.onQueue);
    CHECK(owing.delayed);
    CHECK_EQUAL(queue.queued, 2U);
    CHECK_EQUAL(queue.runnable, 1U);
    CHECK_EQUAL(queue.load, (uint64_t)owing.weight + other.weight);
    fairPutPrevious(&queue, now);
    checkTree(&queue);
    CHECK_EQUAL(fairPick(&queue, now), &other);
    CHECK(owing.delayed);
    run(&queue, &other, &now, 3 * MS);
    CHECK(fairEligible(&queue, &owing));
    CHECK_EQUAL(fairPick(&queue, now), &other);
    CHECK(!owing.onQueue);
    CHECK(!owing.delayed);
    CHECK_EQUAL(queue.queued, 1U);
    CHECK_EQUAL(queue.runnable, 1U);
    CHECK_EQUAL(queue.load, (uint64_t)other.weight);
    checkTree(&queue);
}

// A delayed thread woken takes its place again, counted once, its debt kept and no credit gained (DELAY_ZERO).
TEST(aDelayedThreadWokenComesBackOwingNoLess) {
    struct FairQueue queue;
    fairQueueInit(&queue, BASE_SLICE_NS);
    struct FairEntity owing;
    struct FairEntity other;
    fairEntityInit(&owing, 0);
    fairEntityInit(&other, 0);
    uint64_t now = 0;
    fairEnqueue(&queue, &owing, true, now);
    fairEnqueue(&queue, &other, true, now);
    fairSetNext(&queue, &owing, now);
    now += 1 * MS;
    CHECK(!fairDequeue(&queue, &owing, true, now));
    fairPutPrevious(&queue, now);
    double owed = realLag(&queue, &owing);
    CHECK(owed < 0);
    run(&queue, &other, &now, 300 * US);
    fairEnqueue(&queue, &owing, false, now);
    CHECK(!owing.delayed);
    CHECK(owing.onQueue);
    CHECK_EQUAL(queue.queued, 2U);
    CHECK_EQUAL(queue.runnable, 2U);
    CHECK(realLag(&queue, &owing) <= 0);
    checkTree(&queue);
}

// Owed time by the wake (others ran meanwhile), a delayed thread comes back at lag 0 (DELAY_ZERO): its sleep earned
// nothing, as it was still queued.
TEST(aDelayedThreadGainsNoCreditWhileDelayed) {
    struct FairQueue queue;
    fairQueueInit(&queue, BASE_SLICE_NS);
    struct FairEntity owing;
    struct FairEntity other;
    fairEntityInit(&owing, 0);
    fairEntityInit(&other, 0);
    uint64_t now = 0;
    fairEnqueue(&queue, &owing, true, now);
    fairEnqueue(&queue, &other, true, now);
    fairSetNext(&queue, &owing, now);
    now += 1 * MS;
    CHECK(!fairDequeue(&queue, &owing, true, now));
    fairPutPrevious(&queue, now);
    run(&queue, &other, &now, 3 * MS);
    CHECK(realLag(&queue, &owing) > 100'000);
    fairEnqueue(&queue, &owing, false, now);
    double lag = realLag(&queue, &owing);
    CHECK(lag > -1 && lag < 1);
    checkTree(&queue);
}

// V moving back while a thread is delayed (one owed time wakes) does not deepen its debt: it comes back owing what it
// slept with.
TEST(aDelayedThreadsDebtDoesNotGrow) {
    struct FairQueue queue;
    fairQueueInit(&queue, BASE_SLICE_NS);
    struct FairEntity owing;
    struct FairEntity owed;
    struct FairEntity other;
    fairEntityInit(&owing, 0);
    fairEntityInit(&owed, 0);
    fairEntityInit(&other, 0);
    uint64_t now = 0;
    fairEnqueue(&queue, &owing, true, now);
    fairEnqueue(&queue, &owed, true, now);
    fairEnqueue(&queue, &other, true, now);
    run(&queue, &other, &now, 2 * MS);
    CHECK(fairDequeue(&queue, &owed, true, now));
    fairSetNext(&queue, &owing, now);
    now += 3 * MS;
    CHECK(!fairDequeue(&queue, &owing, true, now));
    fairPutPrevious(&queue, now);
    double debt = realLag(&queue, &owing);
    fairEnqueue(&queue, &owed, false, now);
    CHECK(realLag(&queue, &owing) < debt - 1'000);
    fairEnqueue(&queue, &owing, false, now);
    double lag = realLag(&queue, &owing);
    CHECK(lag > debt - 2 && lag < debt + 2);
    checkTree(&queue);
}

// Moved to another core's queue (taken off, not asleep), a thread keeps its deadline's distance from its v.
TEST(aMovedThreadKeepsItsRelativeDeadline) {
    struct FairQueue from;
    struct FairQueue to;
    fairQueueInit(&from, BASE_SLICE_NS);
    fairQueueInit(&to, BASE_SLICE_NS);
    struct FairEntity moving;
    struct FairEntity other;
    struct FairEntity there;
    fairEntityInit(&moving, 0);
    fairEntityInit(&other, 0);
    fairEntityInit(&there, 0);
    uint64_t now = 0;
    fairEnqueue(&from, &moving, true, now);
    fairEnqueue(&from, &other, true, now);
    fairEnqueue(&to, &there, true, now);
    run(&from, &moving, &now, 100 * US);
    uint64_t distance = moving.deadline - moving.vruntime;
    CHECK(fairDequeue(&from, &moving, false, now));
    fairEnqueue(&to, &moving, false, now);
    CHECK_EQUAL(moving.deadline - moving.vruntime, distance);
    CHECK(!moving.relativeDeadline);
}

// The queued threads from the least recently run, as Linux's cfs_tasks walked from its tail: a thread joins newest,
// and moves to the front as it starts running.
TEST(theColdestThreadIsTheLeastRecentlyRun) {
    struct FairQueue queue;
    fairQueueInit(&queue, BASE_SLICE_NS);
    struct FairEntity first;
    struct FairEntity second;
    struct FairEntity third;
    fairEntityInit(&first, 0);
    fairEntityInit(&second, 0);
    fairEntityInit(&third, 0);
    CHECK(fairColdest(&queue) == nullptr);
    uint64_t now = 0;
    fairEnqueue(&queue, &first, true, now);
    fairEnqueue(&queue, &second, true, now);
    fairEnqueue(&queue, &third, true, now);
    CHECK(fairColdest(&queue) == &first);
    run(&queue, &first, &now, 100 * US);
    CHECK(fairColdest(&queue) == &second);
    fairRequeueTried(&queue, &second);
    CHECK(fairColdest(&queue) == &third);
    CHECK(fairDequeue(&queue, &third, false, now));
    CHECK(fairColdest(&queue) == &first);
}

// A thread asleep owing time stays listed while delayed, and leaves the list with the queue.
TEST(aDelayedThreadStaysListedUntilItLeaves) {
    struct FairQueue queue;
    fairQueueInit(&queue, BASE_SLICE_NS);
    struct FairEntity sleeper;
    struct FairEntity other;
    fairEntityInit(&sleeper, 0);
    fairEntityInit(&other, 0);
    uint64_t now = 0;
    fairEnqueue(&queue, &sleeper, true, now);
    fairEnqueue(&queue, &other, true, now);
    run(&queue, &sleeper, &now, 2 * MS);
    fairSetNext(&queue, &sleeper, now);
    CHECK(!fairDequeue(&queue, &sleeper, true, now));
    fairPutPrevious(&queue, now);
    CHECK(fairColdest(&queue) == &other);
    fairRequeueTried(&queue, &other);
    CHECK(fairColdest(&queue) == &sleeper);
    CHECK(fairDequeue(&queue, &other, false, now));
    CHECK(fairPick(&queue, now) == nullptr);
    CHECK(!sleeper.onQueue);
    CHECK(fairColdest(&queue) == nullptr);
}

// A thread moved between queues as a waker would never see it off both, Linux's TASK_ON_RQ_MIGRATING: queued all
// along, its load and list place on the new queue, its deadline's distance from its v kept.
TEST(aMigratedThreadMovesItsLoadAndKeepsItsLag) {
    struct FairQueue from;
    struct FairQueue to;
    fairQueueInit(&from, BASE_SLICE_NS);
    fairQueueInit(&to, BASE_SLICE_NS);
    struct FairEntity moving;
    struct FairEntity other;
    fairEntityInit(&moving, 0);
    fairEntityInit(&other, -5);
    uint64_t now = 0;
    fairEnqueue(&from, &moving, true, now);
    fairEnqueue(&from, &other, true, now);
    run(&from, &other, &now, 300 * US);
    uint64_t distance = moving.deadline - moving.vruntime;
    fairMigrate(&from, &to, &moving, now);
    CHECK(moving.onQueue && !moving.relativeDeadline);
    CHECK_EQUAL(from.queued, 1u);
    CHECK_EQUAL(from.runnable, 1u);
    CHECK_EQUAL(from.load, (uint64_t)other.weight);
    CHECK_EQUAL(to.queued, 1u);
    CHECK_EQUAL(to.runnable, 1u);
    CHECK_EQUAL(to.load, (uint64_t)NICE_0_WEIGHT);
    CHECK(fairColdest(&from) == &other);
    CHECK(fairColdest(&to) == &moving);
    CHECK_EQUAL(moving.deadline - moving.vruntime, distance);
    CHECK(fairPick(&to, now) == &moving);
    checkTree(&from);
    checkTree(&to);
}

// Random runs, moves out and back and new threads over up to 40 threads of mixed weights and slices; after each,
// checks chosen by the caller.
static void randomRuns(uint8_t seedByte, bool checkPicks, bool checkValues) {
    static struct FairEntity entities[40];
    struct FairQueue queue;
    fairQueueInit(&queue, fairBaseSlice(16, 0));
    struct Random random;
    const uint8_t seed[RANDOM_SEED_SIZE] = {seedByte};
    randomSeed(&random, seed);
    memset(entities, 0, sizeof(entities));
    unsigned made = 0;
    uint64_t now = 0;
    for (unsigned step = 0; step < 4000; step++) {
        uint32_t action = randomBelow(&random, 10);
        if (action == 0 && made < COUNT(entities)) {
            fairEntityInit(&entities[made], (int)randomBelow(&random, 40) - 20);
            if (randomBelow(&random, 3) == 0) {
                fairEntitySetSlice(&entities[made], 100 * US + randomBelow(&random, 5'000) * US);
            }
            fairEnqueue(&queue, &entities[made++], true, now);
        } else if (action == 1 && made > 0) {
            struct FairEntity *entity = &entities[randomBelow(&random, made)];
            if (entity->onQueue) {
                fairDequeue(&queue, entity, false, now);
            } else {
                fairEnqueue(&queue, entity, false, now);
            }
        } else if (queue.queued > 0) {
            struct FairEntity *expected = nullptr;
            for (struct RbNode *node = rbFirst(&queue.tree); node != nullptr; node = rbNext(node)) {
                bool earlier = expected == nullptr || before(entityOf(node)->deadline, expected->deadline);
                if (eligibleByDefinition(&queue, entityOf(node)) && earlier) {
                    expected = entityOf(node);
                }
            }
            struct FairEntity *picked = fairPick(&queue, now);
            REQUIRE(picked != nullptr);
            if (checkPicks) {
                REQUIRE(expected != nullptr);
                CHECK(eligibleByDefinition(&queue, picked));
                CHECK_EQUAL(picked->deadline, expected->deadline);
            }
            run(&queue, picked, &now, 1 + randomBelow(&random, 3'000) * US);
        }
        if (checkValues) {
            checkTree(&queue);
        }
    }
}

// The pick, an O(log n) walk of the augmented tree, against a brute-force scan by the definition: the eligible thread
// with the earliest deadline (by deadline, as threads with equal deadlines may be picked either way).
TEST(thePickIsTheEligibleThreadWithTheEarliestDeadline) {
    randomRuns(3, true, false);
}

// Every node's smallest v and slice and largest slice, and the queue's sums, right after every change.
TEST(theTreeKeepsItsValuesThroughEveryChange) {
    randomRuns(5, false, true);
}

// The paper's Theorem 1: in a steady system -r_max < lag < max(r_max, q) for every thread, r_max the largest slice and
// q the quantum. Eight threads of mixed weights and slices for a second of fake time, the clock read every q = 10 us
// as the slice's timer would end it. Lag as the paper's, the service an ideal fluid share would have given (the time
// so far x w / W) less the run time had, so a wrong v or V cannot hide it. v starts 2^20 short of wrapping, as
// Linux's, so the run crosses it.
TEST(lagStaysWithinThePapersBound) {
    static struct FairEntity entities[8];
    const int nices[COUNT(entities)] = {0, 0, -5, 5, -10, 10, 3, -2};
    const uint64_t slices[COUNT(entities)] = {0, 0, 0, 0, 3 * MS, 200 * US, 1 * MS, 0};
    const uint64_t quantum = 10 * US;
    struct FairQueue queue;
    fairQueueInit(&queue, BASE_SLICE_NS);
    uint64_t largestSlice = BASE_SLICE_NS;
    uint64_t now = 0;
    double weights = 0;
    for (unsigned index = 0; index < COUNT(entities); index++) {
        fairEntityInit(&entities[index], nices[index]);
        fairEntitySetSlice(&entities[index], slices[index]);
        largestSlice = entities[index].slice > largestSlice ? entities[index].slice : largestSlice;
        weights += entities[index].weight;
        fairEnqueue(&queue, &entities[index], true, now);
    }
    double lowest = 0;
    double highest = 0;
    fairSetNext(&queue, fairPick(&queue, now), now);
    for (; now < 1'000 * MS; now += quantum) {
        if (fairUpdateCurrent(&queue, now)) {
            fairPutPrevious(&queue, now);
            fairSetNext(&queue, fairPick(&queue, now), now);
        }
        for (unsigned index = 0; index < COUNT(entities); index++) {
            double ideal = (double)now * entities[index].weight / weights;
            double lag = ideal - (double)entities[index].sumExecRuntime;
            lowest = lag < lowest ? lag : lowest;
            highest = lag > highest ? lag : highest;
        }
    }
    CHECK(lowest > -(double)largestSlice);
    CHECK(highest < (double)(largestSlice > quantum ? largestSlice : quantum));
    CHECK(queue.zeroVruntime < (1ULL << 62));
}

// A running thread at 0 and the protected slice it starts with: the start of each wake-up preemption test.
static void startRunning(struct FairQueue *queue, struct FairEntity *running) {
    fairQueueInit(queue, BASE_SLICE_NS);
    fairEntityInit(running, 0);
    fairEnqueue(queue, running, true, 0);
    fairSetNext(queue, running, 0);
}

// RUN_TO_PARITY: a waker with the same slice, owed no more, waits for the running thread's protected slice.
TEST(aWakerWithTheSameSliceWaitsForTheProtectedSlice) {
    struct FairQueue queue;
    struct FairEntity running;
    struct FairEntity waker;
    startRunning(&queue, &running);
    fairEntityInit(&waker, 0);
    uint64_t protectedTo = running.vprot;
    fairEnqueue(&queue, &waker, false, 100 * US);
    CHECK(!fairWakeupPreempt(&queue, &waker, false, 100 * US));
    CHECK_EQUAL(running.vprot, protectedTo);
}

// PREEMPT_SHORT: a waker with a shorter slice and an earlier deadline takes the core, picked next as the buddy.
TEST(aWakerWithAShorterSliceTakesTheCoreAndIsPickedNext) {
    struct FairQueue queue;
    struct FairEntity running;
    struct FairEntity waker;
    startRunning(&queue, &running);
    fairEntityInit(&waker, 0);
    fairEntitySetSlice(&waker, SLICE_MIN_NS);
    fairEnqueue(&queue, &waker, false, 100 * US);
    CHECK(fairWakeupPreempt(&queue, &waker, false, 100 * US));
    CHECK_EQUAL(running.vprot, running.vruntime);
    CHECK_EQUAL(queue.next, &waker);
    fairPutPrevious(&queue, 100 * US);
    CHECK_EQUAL(fairPick(&queue, 100 * US), &waker);
    fairSetNext(&queue, &waker, 100 * US);
    CHECK_EQUAL(queue.next, nullptr);
}

// A waker owed time, against a running thread owed none: the running one keeps no protection, the pick is the waker.
TEST(aWakerOwedTimeTakesTheCoreFromAThreadOwedNone) {
    struct FairQueue queue;
    struct FairEntity running;
    struct FairEntity waker;
    startRunning(&queue, &running);
    fairEntityInit(&waker, 0);
    fairEnqueue(&queue, &waker, true, 0);
    fairUpdateCurrent(&queue, 1 * MS);
    CHECK(fairDequeue(&queue, &waker, true, 1 * MS));
    CHECK(waker.vlag > 0);
    fairUpdateCurrent(&queue, 2 * MS);
    fairEnqueue(&queue, &waker, false, 2 * MS);
    CHECK(!fairEligible(&queue, &running));
    CHECK(fairWakeupPreempt(&queue, &waker, false, 2 * MS));
}

// A running thread owed none, another waiting owed more than a newcomer: the queue's state for WF_FORK's tests.
static void startBehind(struct FairQueue *queue, struct FairEntity *running, struct FairEntity *waiting) {
    startRunning(queue, running);
    fairEntityInit(waiting, 0);
    fairEnqueue(queue, waiting, true, 0);
    fairUpdateCurrent(queue, 1 * MS);
}

// WF_FORK: a new thread with the same slice never preempts, though here the pick would be it: the running thread is
// past its protected slice, and the newcomer's half-slice deadline is the earlier.
TEST(aNewThreadWithTheSameSliceNeverPreempts) {
    struct FairQueue queue;
    struct FairEntity running;
    struct FairEntity fresh;
    startRunning(&queue, &running);
    fairUpdateCurrent(&queue, 500 * US);
    fairEntityInit(&fresh, 0);
    fairEnqueue(&queue, &fresh, true, 500 * US);
    CHECK(!fairWakeupPreempt(&queue, &fresh, true, 500 * US));
    fairPutPrevious(&queue, 500 * US);
    CHECK_EQUAL(fairPick(&queue, 500 * US), &fresh);
}

// A shorter-sliced waker owed nothing does not preempt, but the running thread's protection shrinks to the shortest
// slice from where it stands.
TEST(aShorterSlicedWakerOwedNothingShortensTheProtection) {
    struct FairQueue queue;
    struct FairEntity running;
    struct FairEntity waker;
    startRunning(&queue, &running);
    fairEntityInit(&waker, 0);
    fairEntitySetSlice(&waker, SLICE_MIN_NS);
    waker.vlag = -(int64_t)(200 * US);
    fairEnqueue(&queue, &waker, false, 100 * US);
    CHECK(!fairEligible(&queue, &waker));
    CHECK(!fairWakeupPreempt(&queue, &waker, false, 100 * US));
    CHECK_EQUAL(running.vprot, running.vruntime + SLICE_MIN_NS);
}

// A shorter slice, owed time though not the pick: the protection is cancelled so it runs soon.
TEST(aNewThreadWithAShorterSliceOwedTimePreemptsThoughNotThePick) {
    struct FairQueue queue;
    struct FairEntity running;
    struct FairEntity waiting;
    struct FairEntity fresh;
    startBehind(&queue, &running, &waiting);
    fairEntityInit(&fresh, 0);
    fairEntitySetSlice(&fresh, SLICE_MIN_NS);
    fairEnqueue(&queue, &fresh, true, 1 * MS);
    CHECK(fairWakeupPreempt(&queue, &fresh, true, 1 * MS));
    // The buddy runs next, before the waiting thread with the earlier deadline.
    CHECK_EQUAL(queue.next, &fresh);
    fairPutPrevious(&queue, 1 * MS);
    CHECK_EQUAL(fairPick(&queue, 1 * MS), &fresh);
}

TEST(anyThreadPreemptsAnIdlePolicyOne) {
    struct FairQueue queue;
    struct FairEntity running;
    struct FairEntity waker;
    startRunning(&queue, &running);
    fairEntitySetIdlePolicy(&running);
    fairEntityInit(&waker, 0);
    fairEnqueue(&queue, &waker, false, 100 * US);
    CHECK(fairWakeupPreempt(&queue, &waker, false, 100 * US));
}

TEST(anIdlePolicyThreadNeverPreempts) {
    struct FairQueue queue;
    struct FairEntity running;
    struct FairEntity waker;
    startRunning(&queue, &running);
    fairEntityInit(&waker, 0);
    fairEntitySetIdlePolicy(&waker);
    fairEntitySetSlice(&waker, SLICE_MIN_NS);
    fairEnqueue(&queue, &waker, false, 100 * US);
    CHECK(!fairWakeupPreempt(&queue, &waker, false, 100 * US));
    CHECK_EQUAL(queue.next, nullptr);
}
