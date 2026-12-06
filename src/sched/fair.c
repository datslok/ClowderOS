// EEVDF's queue, as Linux master's kernel/sched/fair.c on a flat queue (docs/research/SCHEDULER.md): each function
// names the Linux one it follows. Linux's scheduler features are fixed at their defaults: PLACE_LAG,
// PLACE_DEADLINE_INITIAL, PLACE_REL_DEADLINE, RUN_TO_PARITY, PREEMPT_SHORT, DELAY_DEQUEUE and DELAY_ZERO on.
#include "sched/fair.h"

// Linux's sched_prio_to_weight: nice -20 to 19, each step about x1.25, "a gentle 10% change" in CPU share.
static const uint32_t niceWeights[NICE_MAX - NICE_MIN + 1] = {
    88761, 71755, 56483, 46273, 36291, 29154, 23254, 18705, 14949, 11916, 9548, 7620, 6100, 4904,
    3906,  3121,  2501,  1991,  1586,  1277,  1024,  820,   655,   526,   423,  335,  272,  215,
    172,   137,   110,   87,    70,    56,    45,    36,    29,    23,    18,   15,
};
// Linux's sched_prio_to_wmult: 2^32 / each weight.
static const uint32_t niceInverseWeights[NICE_MAX - NICE_MIN + 1] = {
    48388,    59856,    76040,    92818,    118348,   147320,    184698,    229616,    287308,    360437,
    449829,   563644,   704093,   875809,   1099582,  1376151,   1717300,   2157191,   2708050,   3363326,
    4194304,  5237765,  6557202,  8165337,  10153587, 12820798,  15790321,  19976592,  24970740,  31350126,
    39045157, 49367440, 61356676, 76695844, 95443717, 119304647, 148102320, 186737708, 238609294, 286331153,
};
// Linux's WEIGHT_IDLEPRIO and WMULT_IDLEPRIO.
static constexpr uint32_t IDLE_WEIGHT = 3;
static constexpr uint32_t IDLE_INVERSE_WEIGHT = 1431655765;
// Linux's init_cfs_rq starts v0 2^20 short of wrapping, so wrapping bugs show early.
static constexpr uint64_t FIRST_VRUNTIME = -(1ULL << 20);
// Linux's cap on the cores the base slice scales with.
static constexpr unsigned BASE_SLICE_CORES_MAX = 8;

static struct FairEntity *entityOf(const struct RbNode *node) {
    return RB_ENTRY(node, struct FairEntity, node);
}

// v values wrap: a before b when their signed difference is negative, Linux's vruntime_cmp.
static bool vruntimeBefore(uint64_t a, uint64_t b) {
    return (int64_t)(a - b) < 0;
}

static uint64_t vruntimeMin(uint64_t a, uint64_t b) {
    return vruntimeBefore(a, b) ? a : b;
}

uint64_t fairBaseSlice(unsigned cores, uint64_t set) {
    if (set != 0) {
        return set;
    }
    cores = cores > BASE_SLICE_CORES_MAX ? BASE_SLICE_CORES_MAX : cores;
    unsigned log2 = 0;
    while (cores >> (log2 + 1) != 0) {
        log2++;
    }
    return BASE_SLICE_NS * (1 + log2);
}

void fairQueueInit(struct FairQueue *queue, uint64_t baseSlice) {
    *queue = (struct FairQueue){.zeroVruntime = FIRST_VRUNTIME, .baseSlice = baseSlice};
    listInit(&queue->threads);
}

void fairEntityInit(struct FairEntity *entity, int nice) {
    nice = nice < NICE_MIN ? NICE_MIN : nice > NICE_MAX ? NICE_MAX : nice;
    *entity = (struct FairEntity){
        .weight = niceWeights[nice - NICE_MIN],
        .inverseWeight = niceInverseWeights[nice - NICE_MIN],
        .slice = BASE_SLICE_NS,
    };
}

void fairEntitySetIdlePolicy(struct FairEntity *entity) {
    entity->idlePolicy = true;
    entity->weight = IDLE_WEIGHT;
    entity->inverseWeight = IDLE_INVERSE_WEIGHT;
}

// Linux's __setparam_fair.
void fairEntitySetSlice(struct FairEntity *entity, uint64_t slice) {
    entity->customSlice = slice != 0;
    if (slice == 0) {
        entity->slice = BASE_SLICE_NS;
        return;
    }
    entity->slice = slice < SLICE_MIN_NS ? SLICE_MIN_NS : slice > SLICE_MAX_NS ? SLICE_MAX_NS : slice;
}

// A multiply by 2^32 / weight instead of a divide, as Linux's __calc_delta, in one 128-bit product: 1024 x the inverse
// fits 64 bits, so no shifting loses its low bits as Linux's does.
uint64_t fairVirtualTime(const struct FairEntity *entity, uint64_t delta) {
    if (entity->weight == NICE_0_WEIGHT) {
        return delta;
    }
    return (uint64_t)((unsigned __int128)delta * ((uint64_t)NICE_0_WEIGHT * entity->inverseWeight) >> 32);
}

// v - v0: small, as v0 follows V and lags are bounded. Linux's entity_key.
static int64_t keyOf(const struct FairQueue *queue, uint64_t vruntime) {
    return (int64_t)(vruntime - queue->zeroVruntime);
}

static const struct FairEntity *runningQueued(const struct FairQueue *queue) {
    return queue->current != nullptr && queue->current->onQueue ? queue->current : nullptr;
}

// Linux's update_zero_vruntime: v0 moves by delta, every key by -delta.
static void moveZero(struct FairQueue *queue, int64_t delta) {
    queue->weightedKeys -= (int64_t)queue->weights * delta;
    queue->zeroVruntime += delta;
}

// Linux's avg_vruntime: rounded down (the sign flips a division's rounding), so a thread at V is eligible.
uint64_t fairAverage(struct FairQueue *queue) {
    const struct FairEntity *current = runningQueued(queue);
    int64_t weights = (int64_t)queue->weights;
    int64_t delta = 0;
    if (weights != 0) {
        int64_t keys = queue->weightedKeys;
        if (current != nullptr) {
            keys += keyOf(queue, current->vruntime) * current->weight;
            weights += current->weight;
        }
        if (keys < 0) {
            keys -= weights - 1;
        }
        delta = keys / weights;
    } else if (current != nullptr) {
        delta = keyOf(queue, current->vruntime);
    }
    moveZero(queue, delta);
    return queue->zeroVruntime;
}

// Linux's ineligible_vruntime: the v where the running thread stops being owed time, V of the others plus one.
static uint64_t ineligibleVruntime(const struct FairQueue *queue) {
    int64_t weights = (int64_t)queue->weights;
    int64_t delta = 0;
    if (weights != 0) {
        int64_t keys = queue->weightedKeys;
        if (keys < 0) {
            keys -= weights - 1;
        }
        delta = keys / weights;
    }
    return queue->zeroVruntime + delta + 1;
}

// Linux's vruntime_eligible: lag >= 0 is V >= v, so sum of (v_j - v0) w_j >= (v - v0) x sum of w_j, multiplied out:
// dividing for V would lose precision. The product in 128 bits, as it may pass 64.
static bool vruntimeEligible(const struct FairQueue *queue, uint64_t vruntime) {
    const struct FairEntity *current = runningQueued(queue);
    int64_t keys = queue->weightedKeys;
    uint64_t weights = queue->weights;
    if (current != nullptr) {
        keys += keyOf(queue, current->vruntime) * current->weight;
        weights += current->weight;
    }
    return keys >= (__int128)keyOf(queue, vruntime) * weights;
}

bool fairEligible(const struct FairQueue *queue, const struct FairEntity *entity) {
    return vruntimeEligible(queue, entity->vruntime);
}

static const struct FairEntity *rootOf(const struct FairQueue *queue) {
    return queue->tree.root != nullptr ? entityOf(queue->tree.root) : nullptr;
}

// Linux's cfs_rq_min_slice and cfs_rq_max_slice: over the tree and the running thread.
static uint64_t smallestSlice(const struct FairQueue *queue) {
    const struct FairEntity *current = runningQueued(queue);
    const struct FairEntity *root = rootOf(queue);
    uint64_t slice = current != nullptr ? current->slice : UINT64_MAX;
    return root != nullptr && root->minSlice < slice ? root->minSlice : slice;
}

static uint64_t largestSlice(const struct FairQueue *queue) {
    const struct FairEntity *current = runningQueued(queue);
    const struct FairEntity *root = rootOf(queue);
    uint64_t slice = current != nullptr ? current->slice : 0;
    return root != nullptr && root->maxSlice > slice ? root->maxSlice : slice;
}

// The augmented values, Linux's min_vruntime_cb: the subtree's smallest v (so the pick can skip subtrees with none
// eligible) and its smallest and largest slice.
static void updateNode(struct RbNode *node) {
    struct FairEntity *entity = entityOf(node);
    entity->minVruntime = entity->vruntime;
    entity->minSlice = entity->slice;
    entity->maxSlice = entity->slice;
    struct RbNode *children[] = {node->left, node->right};
    for (unsigned side = 0; side < 2; side++) {
        if (children[side] == nullptr) {
            continue;
        }
        const struct FairEntity *child = entityOf(children[side]);
        entity->minVruntime = vruntimeMin(entity->minVruntime, child->minVruntime);
        entity->minSlice = child->minSlice < entity->minSlice ? child->minSlice : entity->minSlice;
        entity->maxSlice = child->maxSlice > entity->maxSlice ? child->maxSlice : entity->maxSlice;
    }
}

// Linux's __enqueue_entity: by deadline, equal ones after; its term into the sums.
static void insert(struct FairQueue *queue, struct FairEntity *entity) {
    queue->weightedKeys += keyOf(queue, entity->vruntime) * entity->weight;
    queue->weights += entity->weight;
    struct RbNode *parent = nullptr;
    struct RbNode **link = &queue->tree.root;
    while (*link != nullptr) {
        parent = *link;
        link = vruntimeBefore(entity->deadline, entityOf(parent)->deadline) ? &parent->left : &parent->right;
    }
    rbInsert(&queue->tree, &entity->node, parent, link, updateNode);
}

// Linux's __dequeue_entity.
static void erase(struct FairQueue *queue, struct FairEntity *entity) {
    rbErase(&queue->tree, &entity->node, updateNode);
    queue->weightedKeys -= keyOf(queue, entity->vruntime) * entity->weight;
    queue->weights -= entity->weight;
}

// Linux's entity_lag: V - v, clamped to the largest queued slice plus a tick in the thread's virtual time, since
// moving V (threads joining, leaving) can grow a lag past what it was.
static int64_t lagOf(struct FairQueue *queue, const struct FairEntity *entity, uint64_t average) {
    int64_t limit = (int64_t)fairVirtualTime(entity, largestSlice(queue) + LAG_TICK_NS);
    int64_t lag = (int64_t)(average - entity->vruntime);
    return lag < -limit ? -limit : lag > limit ? limit : lag;
}

// Linux's update_entity_lag: a delayed thread's debt may not grow while delayed (the max) and it gains no credit
// (DELAY_ZERO). True when the kept lag is not where its v is, so a queued thread must be placed again.
static bool updateLag(struct FairQueue *queue, struct FairEntity *entity) {
    uint64_t average = fairAverage(queue);
    int64_t lag = lagOf(queue, entity, average);
    if (entity->delayed) {
        lag = lag > entity->vlag ? lag : entity->vlag;
        lag = lag < 0 ? lag : 0;
    }
    entity->vlag = lag;
    return average - (uint64_t)lag != entity->vruntime;
}

// Linux's place_entity: v from the lag the thread left with, the lag first inflated by (W + w) / W, as joining moves V
// toward it (vl = vl' + w vl' / W, rewritten so the product does not overflow). A new thread's deadline half a slice
// on. Linux also moves v0 to a heavy thread joining light ones, for its weights scaled by 1024 more; ours keep each
// (v - v0) w within two lag clamps, (100 ms + 1 ms) x 1024 x 2 < 2^38, and V and eligibility come out exact wherever
// v0 is.
static void place(struct FairQueue *queue, struct FairEntity *entity, bool isNew, unsigned others) {
    uint64_t average = fairAverage(queue);
    if (!entity->customSlice) {
        entity->slice = queue->baseSlice;
    }
    uint64_t virtualSlice = fairVirtualTime(entity, entity->slice);
    int64_t lag = 0;
    if (others != 0 && entity->vlag != 0) {
        const struct FairEntity *current = runningQueued(queue);
        int64_t weights = (int64_t)queue->weights + (current != nullptr ? current->weight : 0);
        // Others queued always weigh something; Linux warns and takes 1.
        weights = weights != 0 ? weights : 1;
        lag = entity->vlag + entity->vlag * (int64_t)entity->weight / weights;
    }
    entity->vruntime = average - (uint64_t)lag;
    if (entity->relativeDeadline) {
        entity->deadline += entity->vruntime;
        entity->relativeDeadline = false;
        return;
    }
    entity->deadline = entity->vruntime + (isNew ? virtualSlice / 2 : virtualSlice);
}

// Linux's update_deadline: once v reaches the deadline, a new request: deadline = v + slice / w.
static bool updateDeadline(struct FairQueue *queue, struct FairEntity *entity) {
    if (vruntimeBefore(entity->vruntime, entity->deadline)) {
        return false;
    }
    if (!entity->customSlice) {
        entity->slice = queue->baseSlice;
    }
    entity->deadline = entity->vruntime + fairVirtualTime(entity, entity->slice);
    fairAverage(queue);
    return true;
}

// Linux's set_protect_slice: the running thread keeps the core to its deadline (RUN_TO_PARITY), or for the shortest
// queued slice if shorter, and then only while still owed time (PREEMPT_SHORT).
static void protectSlice(struct FairQueue *queue, struct FairEntity *entity) {
    uint64_t slice = smallestSlice(queue);
    slice = slice < entity->slice ? slice : entity->slice;
    uint64_t protectedTo = entity->deadline;
    if (slice != entity->slice) {
        protectedTo = vruntimeMin(protectedTo, entity->vruntime + fairVirtualTime(entity, slice));
        protectedTo = vruntimeMin(protectedTo, ineligibleVruntime(queue));
    }
    entity->vprot = protectedTo;
}

static bool sliceProtected(const struct FairEntity *entity) {
    return vruntimeBefore(entity->vruntime, entity->vprot);
}

// Linux's update_protect_slice: a thread joining shortens the running one's protection to the shortest queued slice
// from where it stands (or V, if behind), and to where it stops being owed time when slices differ.
static void updateProtectSlice(struct FairQueue *queue, struct FairEntity *entity) {
    uint64_t vruntime = vruntimeMin(entity->vruntime, fairAverage(queue));
    uint64_t slice = smallestSlice(queue);
    uint64_t protectedTo = vruntimeMin(entity->vprot, vruntime + fairVirtualTime(entity, slice));
    if (slice != entity->slice) {
        protectedTo = vruntimeMin(protectedTo, ineligibleVruntime(queue));
    }
    entity->vprot = protectedTo;
}

// Linux's cancel_protect_slice.
static void cancelProtectSlice(struct FairEntity *entity) {
    if (sliceProtected(entity)) {
        entity->vprot = entity->vruntime;
    }
}

// Linux's clear_buddies.
static void clearBuddy(struct FairQueue *queue, const struct FairEntity *entity) {
    if (queue->next == entity) {
        queue->next = nullptr;
    }
}

// Linux's update_curr.
bool fairUpdateCurrent(struct FairQueue *queue, uint64_t now) {
    struct FairEntity *current = queue->current;
    if (current == nullptr) {
        return false;
    }
    int64_t delta = (int64_t)(now - current->execStart);
    if (delta <= 0) {
        return false;
    }
    current->execStart = now;
    current->sumExecRuntime += (uint64_t)delta;
    current->vruntime += fairVirtualTime(current, (uint64_t)delta);
    bool used = updateDeadline(queue, current);
    if (queue->queued == 1) {
        return false;
    }
    if (!used && sliceProtected(current)) {
        return false;
    }
    clearBuddy(queue, current);
    return true;
}

// Linux's update_load_avg flags: the thread's average added to the queue's (it arrived), taken off (it leaves), its
// util_est sampled (it sleeps).
enum { LOAD_ATTACH = 1 << 0, LOAD_DETACH = 1 << 1, LOAD_UTIL_EST = 1 << 2 };
// Linux's UTIL_AVG_UNCHANGED, UTIL_EST_WEIGHT_SHIFT (a new sample weighs 1/4) and UTIL_EST_MARGIN (1%).
static constexpr uint32_t UTIL_AVG_UNCHANGED = 0x80000000;
static constexpr unsigned UTIL_EST_WEIGHT_SHIFT = 2;
static constexpr uint32_t UTIL_EST_MARGIN = SCHED_CAPACITY_SCALE / 100;

// Linux's add_positive and __update_sa: an average and its sum moved together, neither below 0, the sum kept at least
// the average times the least divider, so a sum rounded down by shares taken off still holds its average.
static void moveShare(uint64_t *average, uint64_t *sum, int64_t averageDelta, int64_t sumDelta) {
    *average = averageDelta < 0 && (uint64_t)-averageDelta > *average ? 0 : *average + (uint64_t)averageDelta;
    *sum = sumDelta < 0 && (uint64_t)-sumDelta > *sum ? 0 : *sum + (uint64_t)sumDelta;
    *sum = *sum > *average * PELT_MIN_DIVIDER ? *sum : *average * PELT_MIN_DIVIDER;
}

// util's sum is 32 bits, as Linux's.
static void moveUtil(struct PeltAverage *average, int64_t averageDelta, int64_t sumDelta) {
    uint64_t sum = average->utilSum;
    moveShare(&average->utilAvg, &sum, averageDelta, sumDelta);
    average->utilSum = (uint32_t)sum;
}

// Linux's update_cfs_rq_load_avg's removed part: the averages of threads moved off by wakes elsewhere, their sums
// taken as the average times the divider.
static void takeRemoved(struct PeltAverage *average, struct FairRemoved *removed) {
    int64_t divider = peltDivider(average);
    int64_t load = (int64_t)__atomic_exchange_n(&removed->load, 0, __ATOMIC_RELAXED);
    int64_t runnable = (int64_t)__atomic_exchange_n(&removed->runnable, 0, __ATOMIC_RELAXED);
    int64_t util = (int64_t)__atomic_exchange_n(&removed->util, 0, __ATOMIC_RELAXED);
    moveShare(&average->loadAvg, &average->loadSum, -load, -load * divider);
    moveShare(&average->runnableAvg, &average->runnableSum, -runnable, -runnable * divider);
    moveUtil(average, -util, -util * divider);
}

// The queue's inputs to its average. Running is a queued thread running: Linux counts its h_curr, which still names a
// thread just gone to sleep until the switch; our pull before idling runs between the two, its time not the sleeper's.
static void queueAverageAt(struct PeltAverage *average, const struct FairQueue *queue, uint64_t now) {
    peltUpdateQueue(average, now, queue->load, queue->runnable, runningQueued(queue) != nullptr);
}

// Linux's __update_load_avg_se: the thread's time since its last update, as queued, runnable and running were then;
// once its util changed, util_est may take a new sample (cfs_se_util_change).
static void updateEntityAverage(const struct FairQueue *queue, struct FairEntity *entity, uint64_t now) {
    bool queued = entity->onQueue;
    if (peltUpdateThread(&entity->average, now, queued, queued && !entity->delayed, queue->current == entity,
                         entity->weight)) {
        entity->utilEst &= ~UTIL_AVG_UNCHANGED;
    }
}

// Linux's attach_entity_load_avg: the thread's period lined up with the queue's (else the two decay at different
// moments), its sums worked out again from its averages for the queue's divider, then added to the queue's.
static void attach(struct FairQueue *queue, struct FairEntity *entity) {
    struct PeltAverage *average = &entity->average;
    uint32_t divider = peltDivider(&queue->average);
    average->lastUpdate = queue->average.lastUpdate;
    average->periodContrib = queue->average.periodContrib;
    average->utilSum = (uint32_t)(average->utilAvg * divider);
    average->runnableSum = average->runnableAvg * divider;
    average->loadSum = average->loadAvg * divider;
    average->loadSum = entity->weight < average->loadSum ? average->loadSum / entity->weight : 1;
    moveShare(&queue->average.loadAvg, &queue->average.loadSum, (int64_t)average->loadAvg,
              (int64_t)(entity->weight * average->loadSum));
    queue->average.utilAvg += average->utilAvg;
    queue->average.utilSum += average->utilSum;
    queue->average.runnableAvg += average->runnableAvg;
    queue->average.runnableSum += average->runnableSum;
    entity->attached = true;
}

// Linux's detach_entity_load_avg.
static void detach(struct FairQueue *queue, struct FairEntity *entity) {
    const struct PeltAverage *average = &entity->average;
    moveShare(&queue->average.loadAvg, &queue->average.loadSum, -(int64_t)average->loadAvg,
              -(int64_t)(entity->weight * average->loadSum));
    moveUtil(&queue->average, -(int64_t)average->utilAvg, -(int64_t)average->utilSum);
    moveShare(&queue->average.runnableAvg, &queue->average.runnableSum, -(int64_t)average->runnableAvg,
              -(int64_t)average->runnableSum);
    entity->attached = false;
}

// Linux's util_est_update, at a sleep: a rise taken whole, a drop a quarter at a time; skipped when util has not
// changed since the last sample, within 1%, or when the thread waited more than it ran (it did not get the time it
// wanted, so its util understates it).
static void utilEstUpdate(struct FairEntity *entity) {
    uint32_t estimate = entity->utilEst;
    if ((estimate & UTIL_AVG_UNCHANGED) != 0) {
        return;
    }
    uint32_t dequeued = (uint32_t)entity->average.utilAvg;
    if (estimate <= dequeued) {
        estimate = dequeued;
    } else if (estimate - dequeued >= UTIL_EST_MARGIN && dequeued + UTIL_EST_MARGIN >= entity->average.runnableAvg) {
        estimate = ((estimate << UTIL_EST_WEIGHT_SHIFT) - (estimate - dequeued)) >> UTIL_EST_WEIGHT_SHIFT;
    }
    entity->utilEst = estimate | UTIL_AVG_UNCHANGED;
}

// Linux's util_est_enqueue and util_est_dequeue: the queue's sum of its runnable threads' estimates.
static void utilEstEnqueue(struct FairQueue *queue, const struct FairEntity *entity) {
    queue->utilEst += entity->utilEst & ~UTIL_AVG_UNCHANGED;
}

static void utilEstDequeue(struct FairQueue *queue, const struct FairEntity *entity) {
    uint32_t estimate = entity->utilEst & ~UTIL_AVG_UNCHANGED;
    queue->utilEst -= estimate < queue->utilEst ? estimate : queue->utilEst;
}

// Linux's init_entity_runnable_average and post_init_entity_util_avg: a new thread's load starts at its weight, "seen
// as heavy tasks until they get a chance to stabilize"; its util at the queue's util per unit of load times its
// weight, at most half the core's unused capacity, so successive threads on an idle core get 512, 256, 128...
static void initNewAverage(const struct FairQueue *queue, struct FairEntity *entity) {
    struct PeltAverage *average = &entity->average;
    *average = (struct PeltAverage){.loadAvg = entity->weight};
    const struct PeltAverage *queued = &queue->average;
    int64_t cap = ((int64_t)SCHED_CAPACITY_SCALE - (int64_t)queued->utilAvg) / 2;
    if (cap > 0) {
        uint64_t util = (uint64_t)cap;
        if (queued->utilAvg != 0) {
            util = queued->utilAvg * entity->weight / (queued->loadAvg + 1);
            util = util < (uint64_t)cap ? util : (uint64_t)cap;
        }
        average->utilAvg = util;
    }
    average->runnableAvg = average->utilAvg;
}

// Linux's update_load_avg: the thread and the queue brought to now as they were, then the thread attached, detached
// or sampled.
static void updateLoad(struct FairQueue *queue, struct FairEntity *entity, uint64_t now, unsigned flags) {
    if (entity->attached) {
        updateEntityAverage(queue, entity, now);
    }
    takeRemoved(&queue->average, &queue->removed);
    queueAverageAt(&queue->average, queue, now);
    if (!entity->attached && (flags & LOAD_ATTACH) != 0) {
        attach(queue, entity);
    } else if ((flags & LOAD_DETACH) != 0) {
        detach(queue, entity);
    }
    if ((flags & LOAD_UTIL_EST) != 0) {
        utilEstUpdate(entity);
    }
}

// One field at a time, each atomic, for either side of the sequence count.
static void copyAverage(struct PeltAverage *to, const struct PeltAverage *from) {
    __atomic_store_n(&to->lastUpdate, __atomic_load_n(&from->lastUpdate, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    __atomic_store_n(&to->loadSum, __atomic_load_n(&from->loadSum, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    __atomic_store_n(&to->runnableSum, __atomic_load_n(&from->runnableSum, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    __atomic_store_n(&to->utilSum, __atomic_load_n(&from->utilSum, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    __atomic_store_n(&to->periodContrib, __atomic_load_n(&from->periodContrib, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    __atomic_store_n(&to->loadAvg, __atomic_load_n(&from->loadAvg, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    __atomic_store_n(&to->runnableAvg, __atomic_load_n(&from->runnableAvg, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    __atomic_store_n(&to->utilAvg, __atomic_load_n(&from->utilAvg, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
}

static void copyLoad(struct FairLoad *to, const struct FairLoad *from) {
    copyAverage(&to->average, &from->average);
    __atomic_store_n(&to->weights, __atomic_load_n(&from->weights, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    __atomic_store_n(&to->runnable, __atomic_load_n(&from->runnable, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    __atomic_store_n(&to->running, __atomic_load_n(&from->running, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
    __atomic_store_n(&to->utilEst, __atomic_load_n(&from->utilEst, __ATOMIC_RELAXED), __ATOMIC_RELAXED);
}

// At the end of each event, the lock held: the average and the queue's inputs from now on, for fairLoadAt. A reader
// before it reads the last event's, still true up to now. Shares taken off at this event's update and not yet
// published are missed by a reader for that moment, as Linux's always are until its next update.
static void publish(struct FairQueue *queue) {
    struct FairLoad load = {
        .average = queue->average,
        .weights = queue->load,
        .runnable = queue->runnable,
        .running = runningQueued(queue) != nullptr,
        .utilEst = queue->utilEst,
    };
    seqWriteBegin(&queue->publishedSequence);
    copyLoad(&queue->published, &load);
    seqWriteEnd(&queue->publishedSequence);
}

static uint64_t publishedLastUpdate(const struct FairQueue *queue) {
    unsigned sequence;
    uint64_t lastUpdate;
    do {
        sequence = seqReadBegin(&queue->publishedSequence);
        lastUpdate = __atomic_load_n(&queue->published.average.lastUpdate, __ATOMIC_RELAXED);
    } while (seqReadRetry(&queue->publishedSequence, sequence));
    return lastUpdate;
}

// Linux's migrate_task_rq_fair and remove_entity_load_avg: the thread's average aged to its queue's last update, as
// it sits in the queue's sums (sync_entity_load_avg), and put out for the queue to take off. Then aged to now.
void fairMoveAsleep(struct FairQueue *from, struct FairEntity *entity, uint64_t now) {
    if (!entity->attached) {
        return;
    }
    struct PeltAverage *average = &entity->average;
    // Never before its own last update, which the time going backwards would move: the queue's was published at the
    // same dequeue, before the switch away this wake waited out.
    uint64_t queueUpdate = publishedLastUpdate(from);
    if ((int64_t)(queueUpdate - average->lastUpdate) > 0) {
        peltUpdateThread(average, queueUpdate, false, false, false, entity->weight);
    }
    __atomic_fetch_add(&from->removed.load, average->loadAvg, __ATOMIC_RELAXED);
    __atomic_fetch_add(&from->removed.runnable, average->runnableAvg, __ATOMIC_RELAXED);
    __atomic_fetch_add(&from->removed.util, average->utilAvg, __ATOMIC_RELAXED);
    peltUpdateThread(average, now, false, false, false, entity->weight);
    entity->attached = false;
}

struct FairLoad fairLoadAt(const struct FairQueue *queue, uint64_t now) {
    struct FairLoad load;
    unsigned sequence;
    do {
        sequence = seqReadBegin(&queue->publishedSequence);
        copyLoad(&load, &queue->published);
    } while (seqReadRetry(&queue->publishedSequence, sequence));
    struct FairRemoved removed = {
        .load = __atomic_load_n(&queue->removed.load, __ATOMIC_RELAXED),
        .runnable = __atomic_load_n(&queue->removed.runnable, __ATOMIC_RELAXED),
        .util = __atomic_load_n(&queue->removed.util, __ATOMIC_RELAXED),
    };
    takeRemoved(&load.average, &removed);
    load.average = peltQueueAt(&load.average, now, load.weights, load.runnable, load.running);
    return load;
}

uint64_t fairCoreUtil(const struct FairLoad *load, bool boost) {
    uint64_t util = load->average.utilAvg;
    if (boost && load->average.runnableAvg > util) {
        util = load->average.runnableAvg;
    }
    util = load->utilEst > util ? load->utilEst : util;
    return util < SCHED_CAPACITY_SCALE ? util : SCHED_CAPACITY_SCALE;
}

uint64_t fairThreadUtil(const struct FairEntity *entity) {
    uint64_t estimate = entity->utilEst & ~UTIL_AVG_UNCHANGED;
    return estimate > entity->average.utilAvg ? estimate : entity->average.utilAvg;
}

// Linux's requeue_delayed_entity: a delayed thread woken; placed again only if its lag was clamped.
static void requeueDelayed(struct FairQueue *queue, struct FairEntity *entity, uint64_t now) {
    if (updateLag(queue, entity)) {
        bool inTree = entity != queue->current;
        queue->queued--;
        if (inTree) {
            erase(queue, entity);
        }
        place(queue, entity, false, queue->queued);
        if (inTree) {
            insert(queue, entity);
        }
        queue->queued++;
    }
    updateLoad(queue, entity, now, 0);
    entity->delayed = false;
    queue->runnable++;
}

// Linux's enqueue_task_fair; a new thread's average set from the queue's brought to now, where Linux's
// wake_up_new_task reads it as last updated.
void fairEnqueue(struct FairQueue *queue, struct FairEntity *entity, bool isNew, uint64_t now) {
    utilEstEnqueue(queue, entity);
    fairUpdateCurrent(queue, now);
    if (entity->delayed) {
        requeueDelayed(queue, entity, now);
        publish(queue);
        return;
    }
    if (isNew) {
        updateLoad(queue, entity, now, 0);
        initNewAverage(queue, entity);
    }
    updateLoad(queue, entity, now, LOAD_ATTACH);
    place(queue, entity, isNew, queue->queued);
    __atomic_store_n(&entity->onQueue, true, __ATOMIC_RELAXED);
    queue->load += entity->weight;
    // Atomic, as load: other cores' balancing counts them without the lock.
    __atomic_store_n(&queue->queued, queue->queued + 1, __ATOMIC_RELAXED);
    __atomic_store_n(&queue->runnable, queue->runnable + 1, __ATOMIC_RELAXED);
    // Linux's account_entity_enqueue: list_add, the newest first.
    listAdd(&queue->threads, &entity->listNode);
    if (entity != queue->current) {
        insert(queue, entity);
    }
    publish(queue);
}

// Linux's __dequeue_task: a thread going to sleep owing time (not eligible) is only marked, DELAY_DEQUEUE. A thread
// migrating keeps onQueue set, as it is queued again at once elsewhere. Its util_est sampled as it sleeps, delayed or
// not; its average taken off the queue's when it leaves for another queue or exits (not asleep).
static bool dequeue(struct FairQueue *queue, struct FairEntity *entity, bool sleep, bool wasDelayed, bool migrating,
                    uint64_t now) {
    if (!entity->delayed) {
        utilEstDequeue(queue, entity);
    }
    clearBuddy(queue, entity);
    fairUpdateCurrent(queue, now);
    updateLag(queue, entity);
    if (!wasDelayed && sleep && !fairEligible(queue, entity)) {
        updateLoad(queue, entity, now, LOAD_UTIL_EST);
        entity->delayed = true;
        queue->runnable--;
        publish(queue);
        return false;
    }
    updateLoad(queue, entity, now, (sleep && !wasDelayed ? LOAD_UTIL_EST : 0) | (sleep ? 0 : LOAD_DETACH));
    if (!sleep) {
        entity->deadline -= entity->vruntime;
        entity->relativeDeadline = true;
    }
    if (entity != queue->current) {
        erase(queue, entity);
    }
    entity->delayed = false;
    listRemove(&entity->listNode);
    if (!migrating) {
        // Linux's __block_task: release, so a waker seeing it off the queue sees the dequeue done.
        __atomic_store_n(&entity->onQueue, false, __ATOMIC_RELEASE);
    }
    queue->load -= entity->weight;
    __atomic_store_n(&queue->queued, queue->queued - 1, __ATOMIC_RELAXED);
    if (!wasDelayed) {
        __atomic_store_n(&queue->runnable, queue->runnable - 1, __ATOMIC_RELAXED);
    }
    publish(queue);
    return true;
}

bool fairDequeue(struct FairQueue *queue, struct FairEntity *entity, bool sleep, uint64_t now) {
    return dequeue(queue, entity, sleep, false, false, now);
}

// Linux's pick_eevdf: the leftmost if eligible; else down from the root, left whenever the left subtree holds an
// eligible thread ("eligible entities in left subtree are always better choices, since they have earlier
// deadlines"), this node if eligible, else right. O(log n). Unprotected (protect false), the running thread keeps no
// slice and the buddy no turn: a shorter-sliced waker asking whether it would run.
static struct FairEntity *pickEevdf(struct FairQueue *queue, bool protect) {
    struct FairEntity *current = queue->current;
    struct RbNode *first = rbFirst(&queue->tree);
    if (queue->queued == 1) {
        return current != nullptr && current->onQueue ? current : entityOf(first);
    }
    // Linux: "picking the ->next buddy will affect latency but not fairness".
    if (protect && queue->next != nullptr && fairEligible(queue, queue->next)) {
        return queue->next;
    }
    if (current != nullptr && (!current->onQueue || !fairEligible(queue, current))) {
        current = nullptr;
    }
    if (current != nullptr && protect && sliceProtected(current)) {
        return current;
    }
    struct FairEntity *best = nullptr;
    if (first != nullptr && fairEligible(queue, entityOf(first))) {
        best = entityOf(first);
    }
    for (struct RbNode *node = queue->tree.root; best == nullptr && node != nullptr;) {
        if (node->left != nullptr && vruntimeEligible(queue, entityOf(node->left)->minVruntime)) {
            node = node->left;
        } else if (fairEligible(queue, entityOf(node))) {
            best = entityOf(node);
        } else {
            node = node->right;
        }
    }
    if (best == nullptr || (current != nullptr && vruntimeBefore(current->deadline, best->deadline))) {
        best = current;
    }
    return best;
}

// Linux's pick_next_entity, again until one is not delayed: a delayed thread picked leaves the queue at last.
static struct FairEntity *pick(struct FairQueue *queue, bool protect, uint64_t now) {
    while (queue->queued != 0) {
        fairUpdateCurrent(queue, now);
        struct FairEntity *entity = pickEevdf(queue, protect);
        if (!entity->delayed) {
            return entity;
        }
        dequeue(queue, entity, true, true, false, now);
    }
    return nullptr;
}

// Linux's pick_task_fair.
struct FairEntity *fairPick(struct FairQueue *queue, uint64_t now) {
    return pick(queue, true, now);
}

// Linux's set_short_buddy and set_next_buddy: the shortest slice keeps the turn, the earlier deadline on a tie.
static void setShortBuddy(struct FairQueue *queue, struct FairEntity *entity) {
    const struct FairEntity *buddy = queue->next;
    if (buddy != nullptr && (buddy->slice < entity->slice ||
                             (buddy->slice == entity->slice && vruntimeBefore(buddy->deadline, entity->deadline)))) {
        return;
    }
    if (!entity->onQueue || entity->delayed || entity->idlePolicy) {
        return;
    }
    queue->next = entity;
}

// Linux's wakeup_preempt_fair with its defaults: WAKEUP_PREEMPTION and PREEMPT_SHORT on, NEXT_BUDDY off, so only
// the pick decides, and a new thread (WF_FORK) preempts only by a shorter slice. BATCH's never preempting comes with
// the policies' roadmap step.
bool fairWakeupPreempt(struct FairQueue *queue, struct FairEntity *entity, bool isNew, uint64_t now) {
    struct FairEntity *current = queue->current;
    if (current == nullptr || current == entity) {
        return false;
    }
    bool shorter = false;
    if (current->idlePolicy && !entity->idlePolicy) {
        goto preempt;
    }
    fairUpdateCurrent(queue, now);
    // An idle-policy waker never preempts; a delayed one is not owed time, and forcing it in would break EEVDF.
    if (current->idlePolicy != entity->idlePolicy || entity->idlePolicy || entity->delayed) {
        goto keep;
    }
    shorter = entity->slice < current->slice;
    if (!shorter && isNew) {
        goto keep;
    }
    if (pick(queue, !shorter, now) == entity) {
        goto preempt;
    }
    // Linux: "if @p is eligible but not the next task to run then cancel protection to prevent large scheduling
    // latency".
    if (shorter && fairEligible(queue, entity)) {
        goto preempt;
    }
keep:
    updateProtectSlice(queue, current);
    return false;
preempt:
    cancelProtectSlice(current);
    if (shorter) {
        setShortBuddy(queue, entity);
    }
    return true;
}

// Linux's put_prev_task_fair.
void fairPutPrevious(struct FairQueue *queue, uint64_t now) {
    struct FairEntity *previous = queue->current;
    if (!previous->onQueue) {
        queue->current = nullptr;
        return;
    }
    fairUpdateCurrent(queue, now);
    updateLoad(queue, previous, now, 0);
    queue->current = nullptr;
    insert(queue, previous);
    publish(queue);
}

// Linux's set_next_task_fair: the running thread is kept out of the tree.
void fairSetNext(struct FairQueue *queue, struct FairEntity *entity, uint64_t now) {
    clearBuddy(queue, entity);
    if (entity->onQueue) {
        updateLoad(queue, entity, now, 0);
        erase(queue, entity);
    }
    queue->current = entity;
    entity->execStart = now;
    if (entity->onQueue) {
        protectSlice(queue, entity);
        // Linux's set_next_task_fair: "move the next running task to the front of the list", an MRU list.
        fairRequeueTried(queue, entity);
        publish(queue);
    }
}

// Linux's yield_task_fair: only an eligible thread forfeits, or a thread picked while ineligible would yield in a loop
// and its v run away.
void fairYield(struct FairQueue *queue, uint64_t now) {
    struct FairEntity *current = queue->current;
    if (queue->queued == 1) {
        return;
    }
    clearBuddy(queue, current);
    fairUpdateCurrent(queue, now);
    if (fairEligible(queue, current)) {
        current->vruntime = current->deadline;
        updateDeadline(queue, current);
    }
}

struct FairEntity *fairColdest(const struct FairQueue *queue) {
    if (listEmpty(&queue->threads)) {
        return nullptr;
    }
    return LIST_ENTRY(queue->threads.prev, struct FairEntity, listNode);
}

// Linux's list_move to the head.
void fairRequeueTried(struct FairQueue *queue, struct FairEntity *entity) {
    listRemove(&entity->listNode);
    listAdd(&queue->threads, &entity->listNode);
}

// Taken off as a move (its deadline kept relative to v), queued on to as a woken thread with its lag. onQueue kept
// set across both: only a waker racing the move sees it, no single-threaded test.
void fairMigrate(struct FairQueue *from, struct FairQueue *to, struct FairEntity *entity, uint64_t now) {
    dequeue(from, entity, false, false, true, now);
    fairEnqueue(to, entity, false, now);
}
