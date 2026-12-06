// Where a woken thread runs (sched/place.h): Linux's select_task_rq_fair and its helpers, each named.
#include "sched/place.h"

#include "arch/preempt.h"
#include "lib/bitmap.h"

static constexpr unsigned NO_CORE = UINT32_MAX;

bool schedCoreIdle(const struct SchedCores *cores, unsigned core) {
    const struct RunQueue *queue = cores->queues[core];
    return __atomic_load_n(&queue->current, __ATOMIC_RELAXED) == queue->idle &&
           __atomic_load_n(&queue->fair.queued, __ATOMIC_RELAXED) == 0 && lockFreeEmpty(&queue->wakeList);
}

bool schedSiblingsIdle(const struct SchedCores *cores, unsigned core) {
    BITMAP_FOR_EACH(sibling, cores->topology.siblings[core], cores->topology.possible) {
        if (sibling != core && !schedCoreIdle(cores, (unsigned)sibling)) {
            return false;
        }
    }
    return true;
}

// Linux's cpu_load: the core's PELT load as of now.
static uint64_t coreLoad(const struct SchedCores *cores, unsigned core, uint64_t now) {
    return fairLoadAt(&cores->queues[core]->fair, now).average.loadAvg;
}

static bool sharesCache(const struct SchedCores *cores, unsigned one, unsigned other) {
    return schedSharesCache(&cores->topology, one, other);
}

static bool siblings(const struct SchedCores *cores, unsigned one, unsigned other) {
    return cores->topology.siblings[one] == cores->topology.siblings[other];
}

// Linux's record_wakee: the waker's flips decay once a second, and count a wake of another thread than the last.
static void recordWakee(struct Thread *waker, struct Thread *wakee, uint64_t now) {
    if (now > waker->wakeeFlipDecay + PLACE_FLIP_DECAY_NS) {
        waker->wakeeFlips >>= 1;
        waker->wakeeFlipDecay = now;
    }
    if (waker->lastWakee != wakee) {
        waker->lastWakee = wakee;
        waker->wakeeFlips++;
    }
}

// Linux's wake_wide: one partner flips at least the cache's size, the other that many times more: an M:N waker,
// whose wakees spread rather than gather on its core.
static bool wakeWide(const struct Thread *waker, const struct Thread *wakee, unsigned factor) {
    unsigned master = __atomic_load_n(&waker->wakeeFlips, __ATOMIC_RELAXED);
    unsigned slave = __atomic_load_n(&wakee->wakeeFlips, __ATOMIC_RELAXED);
    if (master < slave) {
        unsigned swap = master;
        master = slave;
        slave = swap;
    }
    return slave >= factor && master >= slave * factor;
}

// Linux's wake_affine_idle without sync wakes: an idle waker's core sharing the cache (an interrupt's wake) takes it
// unless the previous one is idle too; else an idle previous core.
static unsigned wakeAffineIdle(const struct SchedCores *cores, unsigned here, unsigned previous) {
    if (schedCoreIdle(cores, here) && sharesCache(cores, here, previous)) {
        return schedCoreIdle(cores, previous) ? previous : here;
    }
    return schedCoreIdle(cores, previous) ? previous : NO_CORE;
}

// Linux's wake_affine_weight (WA_BIAS) with PELT's load: the waker's core with the thread against the previous one
// without it, which may hold half the domain's imbalance more; cores of equal capacity. The thread's load, written at
// its sleep, still sits in the previous core's (the move takes it off after placement, sched/fair.h's
// fairMoveAsleep). Signed, as Linux's: a previous core whose load decayed below the thread's own reads below 0.
static unsigned wakeAffineWeight(const struct SchedCores *cores, const struct Thread *thread, unsigned here,
                                 unsigned previous, uint64_t now) {
    unsigned imbalance = siblings(cores, here, previous) ? PLACE_IMBALANCE_SIBLINGS : PLACE_IMBALANCE;
    int64_t threadLoad = (int64_t)thread->fair.average.loadAvg;
    int64_t hereLoad = ((int64_t)coreLoad(cores, here, now) + threadLoad) * 100;
    int64_t previousLoad = ((int64_t)coreLoad(cores, previous, now) - threadLoad) * (100 + (imbalance - 100) / 2);
    return hereLoad < previousLoad ? here : NO_CORE;
}

// Linux's wake_affine: the waker's core or the previous one.
static unsigned wakeAffine(const struct SchedCores *cores, const struct Thread *thread, unsigned here,
                           unsigned previous, uint64_t now) {
    unsigned target = wakeAffineIdle(cores, here, previous);
    if (target == NO_CORE) {
        target = wakeAffineWeight(cores, thread, here, previous, now);
    }
    return target == here ? here : previous;
}

// Linux's is_per_cpu_kthread(current) rule: a bound waker in task context, alone on the previous core, keeps its
// wakee there ("the wakee queued work for the per-cpu kthread that is now complete", an I/O completion).
static bool stacksWithBoundWaker(const struct SchedCores *cores, const struct Thread *waker, unsigned here,
                                 unsigned previous) {
    return waker->pinned && !inInterrupt() && previous == here &&
           __atomic_load_n(&cores->queues[here]->fair.queued, __ATOMIC_RELAXED) <= 1;
}

// Linux's select_idle_smt: an idle sibling of core (core's own threads, under target's cache). Core itself was just
// seen busy, so Linux's skip of it is left out: were it idle now, it would do as well.
static unsigned selectIdleSmt(const struct SchedCores *cores, unsigned core) {
    BITMAP_FOR_EACH(sibling, cores->topology.siblings[core], cores->topology.possible) {
        if (schedCoreIdle(cores, sibling)) {
            return (unsigned)sibling;
        }
    }
    return NO_CORE;
}

// Steps from start to core, wrapping at possible: the scan's order, Linux's for_each_cpu_wrap.
static unsigned wrapDistance(unsigned possible, unsigned start, unsigned core) {
    return (core + possible - start) % possible;
}

// Whether core's own threads were met before it in the scan from start: Linux takes a whole core's threads off the
// scan's mask once it looked at them (cpumask_andnot); comparing distances needs no mask. For speed only, so no test
// sees it: a core looked at again gives the same answer, but reads its threads' queues, other cores' lines, again.
static bool coreScanned(const struct SchedCores *cores, unsigned start, unsigned core) {
    unsigned possible = cores->topology.possible;
    BITMAP_FOR_EACH(sibling, cores->topology.siblings[core], possible) {
        if (wrapDistance(possible, start, (unsigned)sibling) < wrapDistance(possible, start, core)) {
            return true;
        }
    }
    return false;
}

// Linux's select_idle_core: core if all its threads are idle; else its first idle thread kept in idleCore, if none
// was kept yet.
static bool selectIdleCore(const struct SchedCores *cores, unsigned core, unsigned *idleCore) {
    bool idle = true;
    BITMAP_FOR_EACH(sibling, cores->topology.siblings[core], cores->topology.possible) {
        if (!schedCoreIdle(cores, (unsigned)sibling)) {
            idle = false;
            if (*idleCore == NO_CORE) {
                continue;
            }
            break;
        }
        if (*idleCore == NO_CORE) {
            *idleCore = (unsigned)sibling;
        }
    }
    return idle;
}

// Linux's select_idle_cpu without SIS_UTIL's bound: the cache's cores from the one after target, wrapping; a wholly
// idle core when the cache is known to hold one (the flag cleared if it does not), else the first idle core.
static unsigned selectIdleCpu(const struct SchedCores *cores, struct SchedCache *cache, bool idleCores,
                              unsigned target) {
    unsigned possible = cores->topology.possible;
    unsigned start = (target + 1) % possible;
    unsigned idleCore = NO_CORE;
    for (unsigned step = 0; step < possible; step++) {
        unsigned core = (start + step) % possible;
        if (!bitmapTest(cache->cores, core)) {
            continue;
        }
        if (!idleCores) {
            if (schedCoreIdle(cores, core)) {
                return core;
            }
            continue;
        }
        if (!coreScanned(cores, start, core) && selectIdleCore(cores, core, &idleCore)) {
            return core;
        }
    }
    if (idleCores) {
        __atomic_store_n(&cache->hasIdleCores, false, __ATOMIC_RELAXED);
    }
    return idleCore;
}

// Linux's select_idle_sibling: target or previous if idle; the recently used core if idle; an idle core under the
// target's cache, a wholly idle one first; else target. Target differs from previous only when wake_affine saw the
// previous core busy, so its test matters only when that core idled since, as in Linux, whose reads take no lock.
static unsigned selectIdleSibling(const struct SchedCores *cores, struct Thread *waker, struct Thread *thread,
                                  unsigned here, unsigned previous, unsigned target) {
    if (schedCoreIdle(cores, target)) {
        return target;
    }
    if (previous != target && sharesCache(cores, previous, target) && schedCoreIdle(cores, previous)) {
        return previous;
    }
    if (stacksWithBoundWaker(cores, waker, here, previous)) {
        return previous;
    }
    unsigned recent = thread->recentCore;
    thread->recentCore = previous;
    if (recent != previous && recent != target && sharesCache(cores, recent, target) && schedCoreIdle(cores, recent)) {
        return recent;
    }
    struct SchedCache *cache = cores->topology.caches[target];
    if (cache == nullptr) {
        return target;
    }
    bool idleCores = false;
    if (cores->topology.smt) {
        idleCores = __atomic_load_n(&cache->hasIdleCores, __ATOMIC_RELAXED);
        if (!idleCores && sharesCache(cores, previous, target)) {
            unsigned sibling = selectIdleSmt(cores, previous);
            if (sibling != NO_CORE) {
                return sibling;
            }
        }
    }
    unsigned idle = selectIdleCpu(cores, cache, idleCores, target);
    return idle != NO_CORE ? idle : target;
}

struct RunQueue *placeWake(struct RunQueue *here, struct Thread *waker, struct Thread *thread, uint64_t now) {
    const struct SchedCores *cores = __atomic_load_n(&here->cores, __ATOMIC_ACQUIRE);
    if (cores == nullptr || thread->pinned) {
        return thread->queue;
    }
    unsigned previous = thread->queue->number;
    recordWakee(waker, thread, now);
    unsigned target = previous;
    struct SchedCache *cache = cores->topology.caches[here->number];
    if (cache != nullptr && !wakeWide(waker, thread, cache->size) && here->number != previous) {
        target = wakeAffine(cores, thread, here->number, previous, now);
    }
    return cores->queues[selectIdleSibling(cores, waker, thread, here->number, previous, target)];
}

void placeCoreIdle(const struct RunQueue *queue) {
    const struct SchedCores *cores = __atomic_load_n(&queue->cores, __ATOMIC_ACQUIRE);
    if (cores == nullptr || !cores->topology.smt) {
        return;
    }
    struct SchedCache *cache = cores->topology.caches[queue->number];
    if (cache == nullptr || __atomic_load_n(&cache->hasIdleCores, __ATOMIC_RELAXED) ||
        !schedSiblingsIdle(cores, queue->number)) {
        return;
    }
    __atomic_store_n(&cache->hasIdleCores, true, __ATOMIC_RELAXED);
}
