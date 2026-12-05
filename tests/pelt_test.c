// PELT's arithmetic (sched/pelt.h) against its definition, worked out in floating point: time in units of 1024 ns,
// each 1024 units a period, every period's sum weighted y times the next newer one's (y^32 = 1/2), the current one 1;
// an average is its sum over the most the sum could hold at this point of the period. Linux's integer forms (the
// table, LOAD_AVG_MAX's recurrence) stay within a few parts in a thousand of it.
#include "lib/random.h"
#include "sched/pelt.h"
#include "test.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>

static constexpr uint64_t UNIT_NS = 1024;
static constexpr uint64_t PERIOD_NS = 1024 * UNIT_NS;
static constexpr uint64_t START_NS = 5'000'000'123;

static double y(void) {
    return pow(0.5, 1.0 / LOAD_AVG_PERIOD);
}

// Linux's generator (Documentation/scheduler/sched-pelt.c): ((1UL << 32) - 1) * y^n, rounded down.
TEST(peltDecayTableIsTwoToThe32TimesYToTheN) {
    for (unsigned n = 0; n < LOAD_AVG_PERIOD; n++) {
        CHECK_EQUAL(peltDecayTable[n], (uint32_t)(4294967295.0 * pow(y(), n)));
    }
}

// The same generator's integer recurrence, max = max y + 1024 with y as a 32-bit fraction, run until it stops
// moving; within 0.1% of the real series' 1024 / (1 - y).
TEST(loadAvgMaxIsTheIntegerSeriesConverged) {
    uint64_t yInverse = (uint64_t)(4294967295.0 * y());
    uint64_t max = 1024;
    uint64_t last = 0;
    while (last != max) {
        last = max;
        max = ((max * yInverse) >> 32) + 1024;
    }
    CHECK_EQUAL(LOAD_AVG_MAX, (uint32_t)max);
    CHECK(fabs(LOAD_AVG_MAX - 1024 / (1 - y())) < 0.001 * LOAD_AVG_MAX);
}

// value y^n, rounded down by each shift and product: off by at most 2 and 2^-30 of the value (the table's entries,
// at least 2^31, are 2^32 y^n less up to 2: (2^32 - 1) for 2^32, then rounded down).
TEST(peltDecayIsValueTimesYToTheN) {
    const uint64_t values[] = {0, 1, 1023, 1024, 47742, 48'000'000, 1ull << 40, UINT64_MAX >> 1};
    const uint64_t periods[] = {0, 1, 5, 31, 32, 33, 63, 64, 100, 500, 1000, 2016};
    for (unsigned v = 0; v < sizeof(values) / sizeof(values[0]); v++) {
        for (unsigned p = 0; p < sizeof(periods) / sizeof(periods[0]); p++) {
            double expected = (double)values[v] * pow(y(), (double)periods[p]);
            double got = (double)peltDecay(values[v], periods[p]);
            CHECK(fabs(got - expected) <= 2 + expected * 0x1p-30);
            CHECK(got <= expected + 1);
        }
    }
}

// Past 63 halvings nothing is left, and no shift reaches 64 (which x86 would take as 0).
TEST(peltDecayPast2016PeriodsIsZero) {
    CHECK_EQUAL(peltDecay(UINT64_MAX, 2017), 0ull);
    CHECK_EQUAL(peltDecay(UINT64_MAX, 2048), 0ull);
    CHECK_EQUAL(peltDecay(UINT64_MAX, 5000), 0ull);
    CHECK_EQUAL(peltDecay(UINT64_MAX, UINT64_MAX), 0ull);
}

// The definition's sums, unit by unit: what each unit adds, then the decay when a period ends.
struct Reference {
    uint64_t units;
    double load;
    double runnable;
    double util;
};

static void referenceRun(struct Reference *reference, uint64_t units, double load, double runnable, double running) {
    if (load == 0) {
        runnable = 0;
        running = 0;
    }
    for (uint64_t unit = 0; unit < units; unit++) {
        reference->load += load;
        reference->runnable += runnable * SCHED_CAPACITY_SCALE;
        reference->util += running * SCHED_CAPACITY_SCALE;
        reference->units++;
        if (reference->units % 1024 == 0) {
            reference->load *= y();
            reference->runnable *= y();
            reference->util *= y();
        }
    }
}

static double referenceDivider(const struct Reference *reference) {
    return LOAD_AVG_MAX - 1024 + (double)(reference->units % 1024);
}

// An average within 4 and 0.5% of the definition's: Linux's integer series sits 0.1% under the real one, and each
// update's products round down.
static bool near(uint64_t got, double expected) {
    return fabs((double)got - expected) <= 4 + 0.005 * expected;
}

static void checkAgainst(const struct PeltAverage *average, const struct Reference *reference, double avgWeight) {
    double divider = referenceDivider(reference);
    CHECK_EQUAL(average->periodContrib, (uint32_t)(reference->units % 1024));
    CHECK(near(average->loadAvg, avgWeight * reference->load / divider));
    CHECK(near(average->runnableAvg, reference->runnable / divider));
    CHECK(near(average->utilAvg, reference->util / divider));
}

// A thread asleep, waiting or running for random spans from a nanosecond to tens of milliseconds, updated at random
// points: after each update ending a period, its averages are the definition's.
static void randomThread(uint8_t seedByte, uint64_t weight) {
    struct Random random;
    const uint8_t seed[RANDOM_SEED_SIZE] = {seedByte};
    randomSeed(&random, seed);
    struct PeltAverage average = {.lastUpdate = START_NS};
    struct Reference reference = {};
    uint64_t now = START_NS;
    unsigned checked = 0;
    for (unsigned step = 0; step < 3000; step++) {
        uint32_t state = randomBelow(&random, 3);
        bool queued = state > 0;
        bool running = state == 2;
        uint32_t updates = 1 + randomBelow(&random, 3);
        for (uint32_t update = 0; update < updates; update++) {
            uint64_t span = randomBelow(&random, 8) == 0 ? randomBelow(&random, 40 * PERIOD_NS)
                                                         : randomBelow(&random, 3 * PERIOD_NS);
            uint64_t unitsBefore = (now - START_NS) / UNIT_NS;
            now += span;
            referenceRun(&reference, (now - START_NS) / UNIT_NS - unitsBefore, queued, queued, running);
            if (peltUpdateThread(&average, now, queued, queued, running, weight)) {
                checkAgainst(&average, &reference, (double)weight);
                checked++;
            }
        }
    }
    CHECK(checked > 1000);
}

TEST(aThreadsAveragesFollowTheDefinition) {
    randomThread(1, 1024);
    randomThread(2, 88761);
    randomThread(3, 3);
}

// A queue whose weights, runnable threads and running one change at random: after each update ending a period, its
// averages are the definition's, load unweighted (its weights are already in its sum).
TEST(aQueuesAveragesFollowTheDefinition) {
    struct Random random;
    const uint8_t seed[RANDOM_SEED_SIZE] = {4};
    randomSeed(&random, seed);
    struct PeltAverage average = {.lastUpdate = START_NS};
    struct Reference reference = {};
    uint64_t now = START_NS;
    unsigned checked = 0;
    for (unsigned step = 0; step < 3000; step++) {
        unsigned runnable = randomBelow(&random, 6);
        uint64_t load = runnable * 1024 + randomBelow(&random, 3) * 335;
        bool running = runnable > 0 && randomBelow(&random, 4) > 0;
        uint64_t span = randomBelow(&random, 3 * PERIOD_NS);
        uint64_t unitsBefore = (now - START_NS) / UNIT_NS;
        now += span;
        referenceRun(&reference, (now - START_NS) / UNIT_NS - unitsBefore, (double)load, runnable, running);
        if (peltUpdateQueue(&average, now, load, runnable, running)) {
            checkAgainst(&average, &reference, 1);
            checked++;
        }
    }
    CHECK(checked > 1000);
}

// Running without a break, util and runnable reach the whole core and stay there at every point of a period, the
// divider following the period (Linux's comment on ___update_load_avg: no oscillation in [1002..1024[).
TEST(aThreadAlwaysRunningReachesTheWholeCore) {
    struct PeltAverage average = {.lastUpdate = START_NS};
    uint64_t now = START_NS;
    for (unsigned step = 0; step < 2000; step++) {
        now += 333 * UNIT_NS;
        peltUpdateThread(&average, now, true, true, true, 1024);
    }
    CHECK(average.utilAvg >= 1022 && average.utilAvg <= 1024);
    CHECK(average.runnableAvg >= 1022 && average.runnableAvg <= 1024);
    CHECK(average.loadAvg >= 1022 && average.loadAvg <= 1024);
}

// Asleep for 32 periods, a thread's averages halve; after 2016 nothing is left.
TEST(aSleepingThreadHalvesEvery32Periods) {
    struct PeltAverage average = {.lastUpdate = START_NS};
    uint64_t now = START_NS + 1000 * PERIOD_NS;
    peltUpdateThread(&average, now, true, true, true, 1024);
    uint64_t full = average.utilAvg;
    now += 32 * PERIOD_NS;
    peltUpdateThread(&average, now, false, false, false, 1024);
    CHECK(average.utilAvg >= full / 2 - 2 && average.utilAvg <= full / 2 + 2);
    now += 2016 * PERIOD_NS;
    peltUpdateThread(&average, now, false, false, false, 1024);
    CHECK_EQUAL(average.utilSum, 0u);
    CHECK_EQUAL(average.loadSum, 0ull);
    CHECK_EQUAL(average.runnableSum, 0ull);
    CHECK_EQUAL(average.utilAvg, 0ull);
}

// The sums grow within a period but the averages wait for its end, as Linux's; the update says which happened.
TEST(averagesChangeOnlyWhenAPeriodEnds) {
    struct PeltAverage average = {.lastUpdate = START_NS};
    CHECK(!peltUpdateThread(&average, START_NS + 100 * UNIT_NS, true, true, true, 1024));
    CHECK_EQUAL(average.utilSum, 100u * 1024);
    CHECK_EQUAL(average.utilAvg, 0ull);
    CHECK(peltUpdateThread(&average, START_NS + 1100 * UNIT_NS, true, true, true, 1024));
    CHECK(average.utilAvg > 0);
    CHECK_EQUAL(average.periodContrib, 76u);
}

// Updates closer than a unit add nothing yet and lose nothing: lastUpdate moves by whole units only.
TEST(timeUnderAUnitIsKeptForLater) {
    struct PeltAverage average = {.lastUpdate = START_NS};
    uint64_t now = START_NS;
    for (unsigned step = 0; step < 8; step++) {
        now += 512;
        peltUpdateThread(&average, now, true, true, true, 1024);
    }
    CHECK_EQUAL(average.utilSum, 4u * 1024);
    CHECK_EQUAL(average.lastUpdate, START_NS + 4 * UNIT_NS);
    CHECK(!peltUpdateThread(&average, now + 1023, true, true, true, 1024));
    CHECK_EQUAL(average.lastUpdate, START_NS + 4 * UNIT_NS);
}

// A clock going backwards (Linux's TSC swap at boot) moves lastUpdate back and counts nothing.
TEST(timeGoingBackwardsOnlyMovesLastUpdate) {
    struct PeltAverage average = {.lastUpdate = START_NS};
    peltUpdateThread(&average, START_NS + 2 * PERIOD_NS, true, true, true, 1024);
    struct PeltAverage before = average;
    CHECK(!peltUpdateThread(&average, START_NS, true, true, true, 1024));
    CHECK_EQUAL(average.lastUpdate, START_NS);
    CHECK_EQUAL(average.utilSum, before.utilSum);
    CHECK_EQUAL(average.utilAvg, before.utilAvg);
}

// Without load nothing counts, running or not (Linux's !load clause: a queue just emptied may still name a thread).
TEST(nothingCountsWithoutLoad) {
    struct PeltAverage average = {.lastUpdate = START_NS};
    peltUpdate(&average, START_NS + 2 * PERIOD_NS, 0, 3, true, 1);
    CHECK_EQUAL(average.utilSum, 0u);
    CHECK_EQUAL(average.runnableSum, 0ull);
    CHECK_EQUAL(average.loadSum, 0ull);
}

// The divider is the most a sum holds at this point of the period.
TEST(theDividerFollowsThePeriod) {
    struct PeltAverage average = {.periodContrib = 0};
    CHECK_EQUAL(peltDivider(&average), LOAD_AVG_MAX - 1024);
    average.periodContrib = 1023;
    CHECK_EQUAL(peltDivider(&average), LOAD_AVG_MAX - 1);
}

// A queue read as of now is what an update would make of a copy, and the queue is left as it was.
TEST(aQueueReadAsOfNowIsAnUpdateOfACopy) {
    struct PeltAverage average = {.lastUpdate = START_NS};
    peltUpdateQueue(&average, START_NS + 50 * PERIOD_NS + 77, 2048, 2, true);
    struct PeltAverage before = average;
    for (uint64_t later = 1; later < 200 * PERIOD_NS; later = later * 3 + 511) {
        uint64_t now = START_NS + 50 * PERIOD_NS + later;
        struct PeltAverage read = peltQueueAt(&average, now, 1024, 1, false);
        struct PeltAverage copy = average;
        peltUpdateQueue(&copy, now, 1024, 1, false);
        CHECK_EQUAL(read.utilAvg, copy.utilAvg);
        CHECK_EQUAL(read.loadAvg, copy.loadAvg);
        CHECK_EQUAL(read.runnableAvg, copy.runnableAvg);
        CHECK_EQUAL(read.lastUpdate, copy.lastUpdate);
        CHECK_EQUAL(average.lastUpdate, before.lastUpdate);
        CHECK_EQUAL(average.utilSum, before.utilSum);
    }
}

// An idle core's queue read long after its last update has faded, with no update in between: the blocked load Linux
// wakes an idle core every 32 ms to decay.
TEST(anIdleQueueReadLaterHasFaded) {
    struct PeltAverage average = {.lastUpdate = START_NS};
    peltUpdateQueue(&average, START_NS + 500 * PERIOD_NS, 1024, 1, true);
    peltUpdateQueue(&average, START_NS + 500 * PERIOD_NS + 1, 0, 0, false);
    uint64_t full = average.utilAvg;
    struct PeltAverage read = peltQueueAt(&average, START_NS + 564 * PERIOD_NS, 0, 0, false);
    CHECK(read.utilAvg >= full / 4 - 2 && read.utilAvg <= full / 4 + 2);
    CHECK_EQUAL(peltQueueAt(&average, START_NS + 3000 * PERIOD_NS, 0, 0, false).utilAvg, 0ull);
}
