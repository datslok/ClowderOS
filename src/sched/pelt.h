// Linux's PELT, per-entity load tracking (kernel/sched/pelt.c; docs/research/PELT.md): how busy a thread or a queue
// has been, as sums over time where each 1024 us period counts y times the next newer one, y^32 = 1/2. Pure: the
// caller passes the time, so the Windows tests drive it with a fake clock.
//
// Three averages, each from 0 to 1024 for one thread or one fully used core: util, the share of time running;
// runnable, the share wanting to run (waiting included); load, runnable times the weight. A queue's are its threads'
// added up, sleeping ones included as they fade.
#pragma once

#include <stdint.h>

// Linux's SCHED_CAPACITY_SHIFT: a core's whole capacity is 1024.
static constexpr unsigned SCHED_CAPACITY_SHIFT = 10;
static constexpr uint64_t SCHED_CAPACITY_SCALE = 1 << SCHED_CAPACITY_SHIFT;
// Periods for a contribution to halve (y^32 = 1/2), and the sum of 1024 y^n over every period, as Linux's integer
// recurrence gives it (its Documentation/scheduler/sched-pelt.c): the most a sum can hold.
static constexpr unsigned LOAD_AVG_PERIOD = 32;
static constexpr uint32_t LOAD_AVG_MAX = 47742;
// The least a sum is divided by, at a period's start (Linux's PELT_MIN_DIVIDER): a sum is kept at least its average
// times it when threads' shares are taken off.
static constexpr uint32_t PELT_MIN_DIVIDER = LOAD_AVG_MAX - 1024;

// 2^32 y^n for n below LOAD_AVG_PERIOD, rounded down from (2^32 - 1) y^n, Linux's runnable_avg_yN_inv.
extern const uint32_t peltDecayTable[LOAD_AVG_PERIOD];

// Linux's struct sched_avg. Time in nanoseconds, counted in units of 1024 ns (Linux's stand-in for a microsecond, a
// shift instead of a division); a period is 1024 units.
struct PeltAverage {
    // Moves by whole units only, so no time is lost between updates.
    uint64_t lastUpdate;
    uint64_t loadSum;
    uint64_t runnableSum;
    uint32_t utilSum;
    // Units already in the current, unfinished period.
    uint32_t periodContrib;
    uint64_t loadAvg;
    uint64_t runnableAvg;
    uint64_t utilAvg;
};

// value y^periods, as Linux's decay_load: a shift for each 32 periods, a table product for the rest; 0 past 2016.
uint64_t peltDecay(uint64_t value, uint64_t periods);

// What a sum is divided by for its average: the most it can hold at this point of the period (Linux's
// get_pelt_divider), so the unfinished part of the period does not count as idle.
uint32_t peltDivider(const struct PeltAverage *average);

// Linux's ___update_load_sum then ___update_load_avg: the time from lastUpdate to now added as spent with load,
// runnable and running unchanged, then the averages, avgWeight times the load sum, recomputed if a period ended.
// Nothing counts while load is 0. Returns whether a period ended. Time going backwards only moves lastUpdate.
bool peltUpdate(struct PeltAverage *average, uint64_t now, uint64_t load, uint64_t runnable, bool running,
                uint64_t avgWeight);

// A thread's average (Linux's __update_load_avg_se): queued or not, runnable or not (a thread asleep but kept queued,
// delayed, is queued but not runnable), running or not, its weight.
bool peltUpdateThread(struct PeltAverage *average, uint64_t now, bool queued, bool runnable, bool running,
                      uint64_t weight);

// A queue's average (Linux's __update_load_avg_cfs_rq): its queued threads' weights (Linux's scale_load_down of
// cfs_rq->load), how many are runnable, whether one runs.
bool peltUpdateQueue(struct PeltAverage *average, uint64_t now, uint64_t load, unsigned runnable, bool running);

// A queue's average as of now without writing it: nothing about a queue changes between its updates, so its sums are
// the same formula of the time since. Ours, for cores without a tick, instead of Linux's remote tick and idle cores'
// blocked-load kicks (docs/research/PELT.md).
struct PeltAverage peltQueueAt(const struct PeltAverage *average, uint64_t now, uint64_t load, unsigned runnable,
                               bool running);
