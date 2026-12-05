// Where a woken thread runs, Linux's select_task_rq_fair on a wake (kernel/sched/fair.c; docs/architecture/
// sched-cores.md): the waker's core or the thread's previous one (wake_affine, unless the waker wakes many, wake_wide),
// then an idle core near it under its last-level cache, a wholly idle core first (select_idle_sibling). Pure: it reads
// the queues' state without their locks, as Linux, so a choice may be stale by the time the thread is queued.
//
// Differs from Linux, until their roadmap lines: load is the queued threads' weights now, not PELT's averages, so
// wake_affine_weight does not take the thread's own load off its previous core (it is not there) and the idle scan
// is not bounded by the cache's use (SIS_UTIL); no affinity masks but a thread bound to one core; no clusters, no
// asymmetric cores (ITMT, hybrid parts), no SCHED_IDLE-only queues counted as idle; no sync wakes.
#pragma once

#include "sched/thread.h"
#include "sched/topology.h"

struct SchedCores {
    struct SchedTopology topology;
    // Each core's queue by number, Linux's cpu_rq.
    struct RunQueue **queues;
    // Some queue holds two threads or more, Linux's root domain overloaded: set as one reaches two, rewritten by a
    // balance scanning the whole machine (sched/balance.h). A hint, read and written without a lock.
    bool overloaded;
    // Each core's scratch map of possible bits, by number: the cores its balance has ruled out, Linux's
    // load_balance_mask.
    uint64_t *balanceMasks;
    // Linux's nohz.idle_cpus_mask (possible bits): each core marks itself as it goes idle, as no idle core has a
    // tick, and clears itself at its own kick check (sched/nohz.h). A hint: a core marked may be busy by now.
    uint64_t *idleCores;
    // Linux's nohz.next_balance: when some idle core is next due a balance, in the clock's ns.
    uint64_t nextIdleBalance;
};

// Linux's idle_rq, available_idle_cpu without a hypervisor's preempted vCPU: its idle thread running, nothing queued,
// nothing on its wake list. Read without the queue's lock.
bool schedCoreIdle(const struct SchedCores *cores, unsigned core);

// Linux's is_core_idle: every other thread of core's own core idle.
bool schedSiblingsIdle(const struct SchedCores *cores, unsigned core);

// Linux's half-imbalance a domain allows before wake_affine_weight moves a thread (imbalance_pct, from sd_init):
// 110 between a core's threads, 117 under a cache and above.
static constexpr unsigned PLACE_IMBALANCE_SIBLINGS = 110;
static constexpr unsigned PLACE_IMBALANCE = 117;
// Linux's record_wakee halves the flips after a second (HZ jiffies).
static constexpr uint64_t PLACE_FLIP_DECAY_NS = 1'000'000'000;

// The queue thread wakes on, from here, where waker runs (Linux's current, the idle thread for a wake from an
// interrupt on an idle core), at now. Records the wake on waker (record_wakee) and the thread's previous core as its
// recent one. The thread is off every queue, its wake lock held; a bound thread, or any before the cores are known
// (here->cores nullptr), stays.
struct RunQueue *placeWake(struct RunQueue *here, struct Thread *waker, struct Thread *thread, uint64_t now);

// Linux's update_idle_core, as queue's core switches to its idle thread: its cache marked as holding an idle core if
// every other thread of its core is idle too.
void placeCoreIdle(const struct RunQueue *queue);
