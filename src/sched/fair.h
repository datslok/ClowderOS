// The fair class's queue, Linux's EEVDF (docs/research/SCHEDULER.md): of the threads owed time (eligible), the one
// with the earliest virtual deadline runs. One queue a core, flat, as Linux since 7.3. Pure: no clock, no locks, no
// hardware; the caller passes the time and holds the core's lock, so the Windows tests drive it with a fake clock.
//
// Each thread's virtual time v grows by its run time x 1024 / its weight; V is the weighted average of every queued
// v. A thread's lag, w (V - v), is the time it is owed: the lags sum to zero, and a thread is eligible when its lag is
// at least zero. Its deadline is v + slice x 1024 / w. The running thread is out of the tree, its term added where V
// is read, as Linux's cfs_rq->curr.
#pragma once

#include "arch/seqcount.h"
#include "lib/list.h"
#include "lib/rbtree.h"
#include "sched/pelt.h"

#include <stdint.h>

// Linux's NICE_0_LOAD unscaled: Linux scales weights by 1024 more for its cgroups' shares, which a flat queue does not
// need, so the sums keep 10 bits more room.
static constexpr uint32_t NICE_0_WEIGHT = 1024;
static constexpr int NICE_MIN = -20;
static constexpr int NICE_MAX = 19;
// Linux's normalized_sysctl_sched_base_slice, scaled by fairBaseSlice for the cores.
static constexpr uint64_t BASE_SLICE_NS = 700'000;
// The slice a thread may ask for, clamped silently, as Linux's __setparam_fair: 100 us to 100 ms.
static constexpr uint64_t SLICE_MIN_NS = 100'000;
static constexpr uint64_t SLICE_MAX_NS = 100'000'000;
// Linux's TICK_NSEC in entity_lag's clamp, the timing granularity, at HZ 1000 ("the preferred choice for desktop
// systems"): we have no tick, so its value is Linux's desktop one.
static constexpr uint64_t LAG_TICK_NS = 1'000'000;

// A thread's place in the fair class, Linux's sched_entity. Times in nanoseconds; v values wrap, compared by their
// signed difference.
struct FairEntity {
    struct RbNode node;
    // On its queue's list while queued, Linux's group_node.
    struct ListNode listNode;
    uint64_t vruntime;
    uint64_t deadline;
    // V - v when last taken off the queue (virtual, not weighted), restored on placement.
    int64_t vlag;
    // The running thread keeps the core until its v reaches this (RUN_TO_PARITY), as Linux's vprot.
    uint64_t vprot;
    uint64_t slice;
    // The smallest v and slice and the largest slice in this node's subtree: the augmented tree's values.
    uint64_t minVruntime;
    uint64_t minSlice;
    uint64_t maxSlice;
    // When it last started running or was last accounted, and its run time in all.
    uint64_t execStart;
    uint64_t sumExecRuntime;
    // How busy it has been (sched/pelt.h), kept by its queue's events.
    struct PeltAverage average;
    // Linux's util_est: its util at its last sleeps, rises taken whole and drops a quarter at a time, so a thread back
    // from a long sleep counts at its size. The top bit, UTIL_AVG_UNCHANGED, is set from a sleep's sample until its
    // util changes again.
    uint32_t utilEst;
    uint32_t weight;
    // 2^32 / weight, Linux's sched_prio_to_wmult: the virtual step multiplies instead of dividing.
    uint32_t inverseWeight;
    // Queued: in the tree, or the running thread while runnable or delayed. Linux's on_rq: a waker on another core
    // reads it without the queue's lock (sched/thread.c), so it is written atomically, cleared with release.
    bool onQueue;
    // Asleep while owing time, kept queued until picked (Linux's DELAY_DEQUEUE).
    bool delayed;
    bool customSlice;
    // SCHED_IDLE: never preempts a thread of another policy, and any of them preempts it.
    bool idlePolicy;
    // The deadline kept relative to v while off the queue but not asleep (moved between cores).
    bool relativeDeadline;
    // Its average is in its queue's: false while new or moved off a queue, attached at its next enqueue (Linux's
    // last_update_time of 0).
    bool attached;
};

// A queue's load tracking as of its last event, and what the queue held since, which is what its average grows by
// until the next: other cores read it without the lock (fairLoadAt).
struct FairLoad {
    struct PeltAverage average;
    // The queued threads' weights, the runnable ones, whether a queued thread runs: peltUpdateQueue's inputs.
    uint64_t weights;
    unsigned runnable;
    bool running;
    // The runnable threads' util_est summed, Linux's cfs_rq util_est.
    uint32_t utilEst;
};

// Averages of threads moved off a queue by a wake on another core, which holds no lock of the queue's: taken off at
// the queue's next event (Linux's cfs_rq->removed). Atomic, each sum on its own: a sum taken a step late is all a
// torn read costs, so no lock.
struct FairRemoved {
    uint64_t load;
    uint64_t runnable;
    uint64_t util;
};

struct FairQueue {
    // The queued threads but the running one, by deadline.
    struct RbTree tree;
    // Every queued thread, the running and delayed ones included, the most recently run or queued first: Linux's
    // cfs_tasks, which balancing walks from its coldest end.
    struct ListNode threads;
    struct FairEntity *current;
    // Picked first while eligible, Linux's next buddy: a waking thread with a shorter slice that preempted.
    struct FairEntity *next;
    // V without overflow, as Linux's: v0 (zeroVruntime) follows V, and the tree keeps the sum of (v - v0) w and the
    // sum of w.
    uint64_t zeroVruntime;
    int64_t weightedKeys;
    uint64_t weights;
    // Queued threads, the running one and delayed ones included (Linux's h_nr_queued); runnable ones, not delayed.
    unsigned queued;
    unsigned runnable;
    // The queued threads' weights, the running one and delayed ones included, Linux's cfs_rq->load: the load
    // average's input. Other cores read the average (fairLoadAt), not this.
    uint64_t load;
    uint64_t baseSlice;
    // Its threads' averages summed, sleeping ones included as they fade, and the runnable ones' util_est: kept under
    // the lock at each event, then published with the queue's inputs for other cores under the sequence count.
    struct PeltAverage average;
    uint32_t utilEst;
    struct FairLoad published;
    struct SeqCount publishedSequence;
    struct FairRemoved removed;
};

// The slice set (sched_base_slice_ns=, sched/kernel_sched.h) as given, else 0.70 ms x (1 + log2(min(cores, 8))),
// Linux's SCHED_TUNABLESCALING_LOG; set is 0 when none was.
uint64_t fairBaseSlice(unsigned cores, uint64_t set);

void fairQueueInit(struct FairQueue *queue, uint64_t baseSlice);

// A thread off any queue, its weight from nice (clamped to NICE_MIN-NICE_MAX), the base slice. Its weight changes
// only while off a queue until sched_setattr's roadmap step reweights a queued one.
void fairEntityInit(struct FairEntity *entity, int nice);
// SCHED_IDLE's weight, 3, Linux's WEIGHT_IDLEPRIO.
void fairEntitySetIdlePolicy(struct FairEntity *entity);
// The slice a thread asked for (sched_attr's sched_runtime), clamped; 0 for the base slice. Takes effect at its next
// deadline or placement.
void fairEntitySetSlice(struct FairEntity *entity, uint64_t slice);

// delta x 1024 / the weight: real time to the thread's virtual time, Linux's calc_delta_fair.
uint64_t fairVirtualTime(const struct FairEntity *entity, uint64_t delta);

// V, rounded down so a thread at V is eligible; moves v0 to it, as Linux's avg_vruntime.
uint64_t fairAverage(struct FairQueue *queue);

// Whether entity is owed time: lag >= 0, compared without division.
bool fairEligible(const struct FairQueue *queue, const struct FairEntity *entity);

// Accounts the running thread's time up to now; true when another queued thread should run (its slice is used, or
// its protected part).
bool fairUpdateCurrent(struct FairQueue *queue, uint64_t now);

// Queues entity: a new thread (isNew) at V with half a slice's deadline; a woken one with the lag it slept with; a
// delayed one only takes its place again.
void fairEnqueue(struct FairQueue *queue, struct FairEntity *entity, bool isNew, uint64_t now);

// Takes entity off: asleep (sleep) or moved to another queue. Returns false when it sleeps owing time: it stays
// queued and delayed until it would be picked, then leaves (onQueue false).
bool fairDequeue(struct FairQueue *queue, struct FairEntity *entity, bool sleep, uint64_t now);

// The thread to run: the running one while its slice is protected, else the eligible one with the earliest deadline;
// nullptr when none is queued. Delayed threads it meets leave the queue.
struct FairEntity *fairPick(struct FairQueue *queue, uint64_t now);

// The running thread stops: its time accounted, back in the tree if still queued.
void fairPutPrevious(struct FairQueue *queue, uint64_t now);

// entity runs from now: out of the tree, its slice protected.
void fairSetNext(struct FairQueue *queue, struct FairEntity *entity, uint64_t now);

// Whether entity, just queued by a wake (or new, isNew), should take the core from the running thread, as Linux's
// wakeup_preempt_fair: when the pick would now be entity, or entity has a shorter slice and is owed time; never an
// idle-policy thread, nor a new one without a shorter slice. The running thread's protected slice is cut short when
// it should, kept otherwise.
bool fairWakeupPreempt(struct FairQueue *queue, struct FairEntity *entity, bool isNew, uint64_t now);

// sched_yield: the running thread gives up the rest of its slice if eligible, as Linux's yield_task_fair.
void fairYield(struct FairQueue *queue, uint64_t now);

// The queued thread least recently run or queued, nullptr when none: where balancing starts (Linux's detach_tasks).
struct FairEntity *fairColdest(const struct FairQueue *queue);
// A queued thread balancing looked at and left: to the list's front, so the next look starts past it.
void fairRequeueTried(struct FairQueue *queue, struct FairEntity *entity);

// Linux's detach_task and attach_task: a queued thread, neither running nor delayed, moved from one queue to another
// with its lag, at now; both queues' locks held. Queued throughout (onQueue never clears, as Linux's
// TASK_ON_RQ_MIGRATING), so a waker reading it without a lock never takes it for asleep.
void fairMigrate(struct FairQueue *from, struct FairQueue *to, struct FairEntity *entity, uint64_t now);

// Load tracking (sched/pelt.h, docs/architecture/sched-pelt.md), kept at each event above as Linux's update_load_avg:
// a queue's average and the thread's brought to now before the queue changes, a thread's added to its new queue's
// at its first enqueue there (a new one starting at its weight and a share of the queue's util), taken off when it
// leaves for another queue or exits.
//
// A thread asleep, off every queue, woken onto another queue than from: its average taken off that queue's without
// its lock, as Linux's migrate_task_rq_fair, at that queue's next event; then aged to now, which Linux can only guess
// (migrate_se_pelt_lag). The wake lock held.
void fairMoveAsleep(struct FairQueue *from, struct FairEntity *entity, uint64_t now);

// A queue's load tracking as of now, without its lock, from any core: as published at its last event, threads moved
// off since taken off, aged to now. Exact, as nothing changes between events.
struct FairLoad fairLoadAt(const struct FairQueue *queue, uint64_t now);

// A core's util for balancing, Linux's cpu_util without a thread to add or take off: the larger of its util and its
// runnable threads' util_est (and its runnable average, boost, as cpu_util_cfs_boost), at most a core's capacity, as
// a core's share above it is rounding or threads just moved.
uint64_t fairCoreUtil(const struct FairLoad *load, bool boost);

// A thread's util for balancing, Linux's task_util_est: the larger of its util and its util_est. Its queue's lock held.
uint64_t fairThreadUtil(const struct FairEntity *entity);
