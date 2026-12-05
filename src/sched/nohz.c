// The kick to an idle core (sched/nohz.h): Linux's NOHZ idle balancing, each function named after the Linux one it
// follows.
#include "sched/nohz.h"

#include "arch/interrupt_flag.h"
#include "arch/preempt.h"
#include "lib/bitmap.h"
#include "sched/balance.h"
#include "sched/place.h"

// Linux's _nohz_idle_balance starts from a minute away (60*HZ): the earliest due among the idle cores replaces it.
static constexpr uint64_t NOHZ_FAR_NS = 60'000'000'000;

static struct SchedCores *coresOf(const struct RunQueue *queue) {
    return __atomic_load_n(&queue->cores, __ATOMIC_ACQUIRE);
}

void nohzEnterIdle(struct RunQueue *queue) {
    struct SchedCores *cores = coresOf(queue);
    if (cores == nullptr || queue->balance.idleMarked) {
        return;
    }
    queue->balance.idleMarked = true;
    bitmapSet(cores->idleCores, queue->number);
    // Linux's smp_mb__after_atomic: a balance that misses the mark sees the next balance moved.
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    uint64_t due = __atomic_load_n(&queue->balance.next, __ATOMIC_RELAXED);
    uint64_t next = __atomic_load_n(&cores->nextIdleBalance, __ATOMIC_RELAXED);
    while (due < next && !__atomic_compare_exchange_n(&cores->nextIdleBalance, &next, due, true, __ATOMIC_RELAXED,
                                                      __ATOMIC_RELAXED)) {
    }
}

// Linux's nohz_balance_exit_idle, at the core's own kick check.
static void exitIdle(struct SchedCores *cores, struct RunQueue *queue) {
    if (!queue->balance.idleMarked) {
        return;
    }
    queue->balance.idleMarked = false;
    bitmapClear(cores->idleCores, queue->number);
}

// Linux's find_new_ilb: the first idle core in the map whose own core is wholly idle, else the first idle one;
// possible when none is. Linux takes a core's threads off its scan once one is seen: for speed only, as they give
// the same answers (an idle thread beside a busy one never makes a wholly idle core), so left out.
static unsigned findNewIlb(const struct SchedCores *cores) {
    unsigned possible = cores->topology.possible;
    unsigned fallback = possible;
    BITMAP_FOR_EACH(core, cores->idleCores, possible) {
        if (!schedCoreIdle(cores, (unsigned)core)) {
            continue;
        }
        if (!cores->topology.smt || schedSiblingsIdle(cores, (unsigned)core)) {
            return (unsigned)core;
        }
        if (fallback == possible) {
            fallback = (unsigned)core;
        }
    }
    return fallback;
}

// Linux's kick_ilb for NOHZ_BALANCE_KICK: the next check a jiffy on; the core found kicked unless already asked.
static void kickIlb(struct SchedCores *cores, uint64_t now) {
    __atomic_store_n(&cores->nextIdleBalance, now + NOHZ_KICK_SPACING_NS, __ATOMIC_RELAXED);
    unsigned core = findNewIlb(cores);
    if (core < cores->topology.possible) {
        runQueueKick(cores->queues[core], RUN_QUEUE_KICK_BALANCE);
    }
}

void nohzBalancerKick(struct RunQueue *queue, uint64_t now) {
    struct SchedCores *cores = coresOf(queue);
    if (cores == nullptr) {
        return;
    }
    exitIdle(cores, queue);
    if (now < __atomic_load_n(&cores->nextIdleBalance, __ATOMIC_RELAXED) ||
        bitmapEmpty(cores->idleCores, cores->topology.possible)) {
        return;
    }
    if (__atomic_load_n(&queue->fair.queued, __ATOMIC_RELAXED) >= 2) {
        kickIlb(cores, now);
    }
}

void nohzKicked(struct RunQueue *queue) {
    if (runQueueOnlyIdle(queue) && lockFreeEmpty(&queue->wakeList)) {
        __atomic_store_n(&queue->balance.kicked, true, __ATOMIC_RELAXED);
    }
}

// Linux's for_each_cpu_wrap from self's next core: the idle map's cores after self, then those up to it, self last.
static unsigned nextIdle(const struct SchedCores *cores, unsigned self, unsigned step) {
    unsigned possible = cores->topology.possible;
    for (; step < possible; step++) {
        unsigned core = (self + 1 + step) % possible;
        if (bitmapTest(cores->idleCores, core)) {
            return step;
        }
    }
    return possible;
}

// Linux's _nohz_idle_balance for NOHZ_BALANCE_KICK: each idle core due balanced for it, until this core has a thread
// to run; the machine's next balance the earliest due.
static void idleBalance(struct SchedCores *cores, struct RunQueue *self) {
    uint64_t now = self->hooks.now(self->hooks.context);
    uint64_t next = now + NOHZ_FAR_NS;
    bool found = false;
    // Linux's smp_mb: a core missed here was marked after, and moved the next balance.
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    unsigned possible = cores->topology.possible;
    for (unsigned step = nextIdle(cores, self->number, 0); step < possible;
         step = nextIdle(cores, self->number, step + 1)) {
        unsigned core = (self->number + 1 + step) % possible;
        if (!schedCoreIdle(cores, core)) {
            continue;
        }
        // Linux: "if this CPU gets work to do, stop the load balancing work being done for other CPUs".
        if (!schedCoreIdle(cores, self->number) && needResched()) {
            return;
        }
        struct RunQueue *queue = cores->queues[core];
        uint64_t due = __atomic_load_n(&queue->balance.next, __ATOMIC_RELAXED);
        if (now >= due) {
            due = balanceIdleCore(self, queue, now);
        }
        if (due < next) {
            next = due;
            found = true;
        }
    }
    if (found) {
        __atomic_store_n(&cores->nextIdleBalance, next, __ATOMIC_RELAXED);
    }
}

void nohzIdle(struct RunQueue *queue) {
    struct SchedCores *cores = coresOf(queue);
    if (cores == nullptr || !__atomic_exchange_n(&queue->balance.kicked, false, __ATOMIC_RELAXED)) {
        return;
    }
    preemptDisable();
    cpuInterruptsOn();
    idleBalance(cores, queue);
    preemptEnable();
    cpuInterruptsOff();
}
