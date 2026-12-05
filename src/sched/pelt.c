#include "sched/pelt.h"

// Linux's runnable_avg_yN_inv, from its formula (tests/pelt_test.c works each entry out again).
const uint32_t peltDecayTable[LOAD_AVG_PERIOD] = {
    0xffffffff, 0xfa83b2da, 0xf5257d14, 0xefe4b99a, 0xeac0c6e6, 0xe5b906e6, 0xe0ccdeeb, 0xdbfbb796,
    0xd744fcc9, 0xd2a81d91, 0xce248c14, 0xc9b9bd85, 0xc5672a10, 0xc12c4cc9, 0xbd08a39e, 0xb8fbaf46,
    0xb504f333, 0xb123f581, 0xad583ee9, 0xa9a15ab4, 0xa5fed6a9, 0xa2704302, 0x9ef5325f, 0x9b8d39b9,
    0x9837f050, 0x94f4efa8, 0x91c3d373, 0x8ea4398a, 0x8b95c1e3, 0x88980e80, 0x85aac367, 0x82cd8698,
};

// Units in a period, and nanoseconds in a unit as a shift.
static constexpr uint64_t PERIOD_UNITS = 1024;
static constexpr unsigned UNIT_SHIFT = 10;

// As y^32 = 1/2, y^n = 2^-(n / 32) y^(n % 32): a shift and one table product, in constant time.
uint64_t peltDecay(uint64_t value, uint64_t periods) {
    if (periods > LOAD_AVG_PERIOD * 63) {
        return 0;
    }
    value >>= periods / LOAD_AVG_PERIOD;
    return (uint64_t)(((unsigned __int128)value * peltDecayTable[periods % LOAD_AVG_PERIOD]) >> 32);
}

uint32_t peltDivider(const struct PeltAverage *average) {
    return PELT_MIN_DIVIDER + average->periodContrib;
}

// What the units since the last update add, when they cross into periods newer: the rest of the old period (d1)
// aged by every period crossed, the whole periods between (1024 y^n for n from 1 to periods - 1, the series' total
// less its tail and its first term), and the units of the new period at full weight (d3).
static uint32_t accumulateSegments(uint64_t periods, uint32_t d1, uint32_t d3) {
    uint32_t c1 = (uint32_t)peltDecay(d1, periods);
    uint32_t c2 = LOAD_AVG_MAX - (uint32_t)peltDecay(LOAD_AVG_MAX, periods) - PERIOD_UNITS;
    return c1 + c2 + d3;
}

// Linux's accumulate_sum: the old sums aged by the periods crossed, then the new units added. Returns the periods
// crossed.
static uint64_t accumulate(struct PeltAverage *average, uint64_t units, uint64_t load, uint64_t runnable,
                           bool running) {
    uint32_t contrib = (uint32_t)units;
    units += average->periodContrib;
    uint64_t periods = units / PERIOD_UNITS;
    if (periods > 0) {
        average->loadSum = peltDecay(average->loadSum, periods);
        average->runnableSum = peltDecay(average->runnableSum, periods);
        average->utilSum = (uint32_t)peltDecay(average->utilSum, periods);
        units %= PERIOD_UNITS;
        // Without load nothing is added below, so the segments need no working out (Linux's comment).
        if (load > 0) {
            contrib = accumulateSegments(periods, PERIOD_UNITS - average->periodContrib, (uint32_t)units);
        }
    }
    average->periodContrib = (uint32_t)units;
    average->loadSum += load * contrib;
    average->runnableSum += (runnable * contrib) << SCHED_CAPACITY_SHIFT;
    if (running) {
        average->utilSum += contrib << SCHED_CAPACITY_SHIFT;
    }
    return periods;
}

bool peltUpdate(struct PeltAverage *average, uint64_t now, uint64_t load, uint64_t runnable, bool running,
                uint64_t avgWeight) {
    uint64_t delta = now - average->lastUpdate;
    if ((int64_t)delta < 0) {
        average->lastUpdate = now;
        return false;
    }
    uint64_t units = delta >> UNIT_SHIFT;
    if (units == 0) {
        return false;
    }
    average->lastUpdate += units << UNIT_SHIFT;
    // Running and runnable are parts of being queued: a queue just emptied may still name its running thread.
    if (load == 0) {
        runnable = 0;
        running = false;
    }
    if (accumulate(average, units, load, runnable, running) == 0) {
        return false;
    }
    uint32_t divider = peltDivider(average);
    average->loadAvg = avgWeight * average->loadSum / divider;
    average->runnableAvg = average->runnableSum / divider;
    average->utilAvg = average->utilSum / divider;
    return true;
}

bool peltUpdateThread(struct PeltAverage *average, uint64_t now, bool queued, bool runnable, bool running,
                      uint64_t weight) {
    return peltUpdate(average, now, queued, runnable, running, weight);
}

bool peltUpdateQueue(struct PeltAverage *average, uint64_t now, uint64_t load, unsigned runnable, bool running) {
    return peltUpdate(average, now, load, runnable, running, 1);
}

struct PeltAverage peltQueueAt(const struct PeltAverage *average, uint64_t now, uint64_t load, unsigned runnable,
                               bool running) {
    struct PeltAverage read = *average;
    peltUpdateQueue(&read, now, load, runnable, running);
    return read;
}
