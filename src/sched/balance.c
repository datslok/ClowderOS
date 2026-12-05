// The pull before idling (sched/balance.h): Linux's sched_balance_newidle and what a newly idle core reaches of
// sched_balance_rq, each function named after the Linux one it follows.
#include "sched/balance.h"

#include "lib/bitmap.h"

// Linux's group types (enum group_type) in its order, those a newly idle core meets: a busier type is pulled from
// first.
enum GroupType { GROUP_HAS_SPARE, GROUP_FULLY_BUSY, GROUP_SMT_BALANCE, GROUP_OVERLOADED };

// Linux's enum migration_type: what the imbalance counts.
enum Migration { MIGRATE_LOAD, MIGRATE_UTIL, MIGRATE_TASK };

// Linux's SCHED_CAPACITY_SCALE: one core's capacity, every core alike until asymmetric cores.
static constexpr uint64_t CAPACITY = 1024;
// Linux's update_avg: an average moving an eighth of the way to each sample.
static constexpr int64_t AVERAGE_WEIGHT = 8;
// Seconds of decay after which a cost is gone (253/256 to the 4096th is below 2^-60).
static constexpr uint64_t DECAY_STEPS_MAX = 4096;

// A level around the balancing core, Linux's sched_domain. Its groups are the spans of the topology's level below at
// each core (each core alone at the SMT level), whether or not that level was dropped for this core: Linux builds
// the groups before it drops degenerate domains.
struct Domain {
    enum SchedLevel level;
    const uint64_t *span;
};

// A group's counts, Linux's sg_lb_stats in threads: queued is sum_nr_running (delayed threads included), runnable
// sum_h_nr_runnable, busy the cores holding a thread (the utilisation, a busy core counting full).
struct GroupStats {
    unsigned first;
    const uint64_t *span;
    uint64_t load;
    uint64_t avgLoad;
    unsigned queued;
    unsigned runnable;
    unsigned idle;
    unsigned busy;
    unsigned weight;
    unsigned cores;
    // The flags of the lowest level spanning the group, as Linux's sg->flags (cleared for a group of one core): one
    // core's threads (SD_SHARE_CPUCAPACITY); SD_PREFER_SIBLING, on every level but NUMA's.
    bool smt;
    bool preferSibling;
    enum GroupType type;
};

// One balance at one level, Linux's lb_env and sd_lb_stats.
struct Balance {
    struct SchedCores *cores;
    struct RunQueue *queue;
    const struct Domain *domain;
    // Cores ruled out, possible bits (Linux's env->cpus, inverted).
    uint64_t *excluded;
    struct GroupStats local;
    struct GroupStats busiest;
    bool found;
    uint64_t totalLoad;
    uint64_t totalCapacity;
    enum Migration migration;
    uint64_t imbalance;
};

static uint64_t timeNow(const struct RunQueue *queue) {
    return queue->hooks.now(queue->hooks.context);
}

static unsigned queuedOf(const struct RunQueue *queue) {
    return __atomic_load_n(&queue->fair.queued, __ATOMIC_RELAXED);
}

static unsigned runnableOf(const struct RunQueue *queue) {
    return __atomic_load_n(&queue->fair.runnable, __ATOMIC_RELAXED);
}

static const uint64_t *levelSpan(const struct SchedTopology *topology, int level, unsigned core) {
    if (level == SCHED_LEVEL_SMT) {
        return topology->siblings[core];
    }
    if (level == SCHED_LEVEL_CACHE) {
        return topology->caches[core]->cores;
    }
    return topology->online;
}

// Linux's sd_degenerate and sd_parent_degenerate: a level spanning one core, or what the one below spans, is dropped.
// Levels nest, so equal counts are equal spans.
static unsigned domainsOf(const struct SchedTopology *topology, unsigned core, struct Domain domains[]) {
    unsigned count = 0;
    size_t below = 1;
    for (int level = SCHED_LEVEL_SMT; level < SCHED_LEVELS; level++) {
        const uint64_t *span = levelSpan(topology, level, core);
        size_t cores = bitmapCount(span, topology->possible);
        if (cores <= below) {
            continue;
        }
        domains[count++] = (struct Domain){.level = (enum SchedLevel)level, .span = span};
        below = cores;
    }
    return count;
}

// The group holding core at level: the span of the level below there; nullptr for the core alone (the SMT level's).
static const uint64_t *groupSpan(const struct SchedTopology *topology, enum SchedLevel level, unsigned core) {
    return level == SCHED_LEVEL_SMT ? nullptr : levelSpan(topology, level - 1, core);
}

static bool groupHolds(const struct GroupStats *group, unsigned core) {
    return group->span != nullptr ? bitmapTest(group->span, core) : group->first == core;
}

// The group's cores still in the balance: one alone, or its span less those ruled out.
static size_t groupNext(const struct Balance *balance, const struct GroupStats *group, size_t core) {
    unsigned possible = balance->cores->topology.possible;
    if (group->span == nullptr) {
        return core <= group->first && !bitmapTest(balance->excluded, group->first) ? group->first : possible;
    }
    for (core = bitmapNext(group->span, possible, core); core < possible;
         core = bitmapNext(group->span, possible, core + 1)) {
        if (!bitmapTest(balance->excluded, core)) {
            return core;
        }
    }
    return possible;
}

#define GROUP_FOR_EACH(core, balance, group)                                                                           \
    for (size_t core = groupNext((balance), (group), 0); core < (balance)->cores->topology.possible;                   \
         core = groupNext((balance), (group), core + 1))

// Linux's group_classify by counts: more threads than cores is overloaded (its utilisation then above capacity), as
// many is fully busy, fewer has spare; an SMT group of a core with two threads runnable is smt_balance. Its "two" no
// result shows here: a core of one thread has none waiting, so a newly idle core pulls nothing from it either way.
static enum GroupType classify(const struct GroupStats *group, bool local) {
    if (group->queued > group->weight) {
        return GROUP_OVERLOADED;
    }
    if (!local && group->smt && group->runnable > 1) {
        return GROUP_SMT_BALANCE;
    }
    return group->queued >= group->weight ? GROUP_FULLY_BUSY : GROUP_HAS_SPARE;
}

// Linux's update_sg_lb_stats: the group's counts read without locks, as Linux's; the root's overload seen on the way.
static void groupStats(const struct Balance *balance, struct GroupStats *group, bool local, bool *overloaded) {
    const struct SchedTopology *topology = &balance->cores->topology;
    GROUP_FOR_EACH(core, balance, group) {
        const struct RunQueue *queue = balance->cores->queues[core];
        unsigned queued = queuedOf(queue);
        group->load += __atomic_load_n(&queue->fair.load, __ATOMIC_RELAXED);
        group->queued += queued;
        group->runnable += runnableOf(queue);
        if (queued == 0 && schedCoreIdle(balance->cores, (unsigned)core)) {
            group->idle++;
            continue;
        }
        group->busy += queued != 0;
        *overloaded |= queued > 1;
    }
    group->weight = group->span != nullptr ? (unsigned)bitmapCount(group->span, topology->possible) : 1;
    group->cores = 1;
    if (group->span != nullptr) {
        group->cores = 0;
        BITMAP_FOR_EACH(core, group->span, topology->possible) {
            group->cores += bitmapNext(topology->siblings[core], topology->possible, 0) == core;
        }
    }
    // A group spanning what its first core's threads span is a core (its cache level was dropped, if it spans a cache).
    size_t threads = bitmapCount(topology->siblings[group->first], topology->possible);
    group->smt = group->weight > 1 && group->weight == threads;
    // For a group of one core no result shows it: its sibling imbalance and its weight of 1 lead the same way.
    group->preferSibling = group->weight > 1;
    group->type = classify(group, local);
    if (group->type == GROUP_OVERLOADED) {
        group->avgLoad = group->load * CAPACITY / (group->weight * CAPACITY);
    }
}

// Linux's smt_vs_nonsmt_groups.
static bool smtVsNonsmt(const struct GroupStats *one, bool oneFound, const struct GroupStats *other) {
    return oneFound && one->smt != other->smt;
}

// Linux's update_sd_pick_busiest, the cases a newly idle core meets.
static bool pickBusiest(const struct Balance *balance, const struct GroupStats *group) {
    const struct GroupStats *busiest = &balance->busiest;
    if (group->runnable == 0) {
        return false;
    }
    if (group->type != busiest->type) {
        return group->type > busiest->type;
    }
    switch (group->type) {
    case GROUP_OVERLOADED:
        return group->avgLoad > busiest->avgLoad;
    case GROUP_SMT_BALANCE:
        if (group->idle != 0 || busiest->idle != 0) {
            goto hasSpare;
        }
        [[fallthrough]];
    case GROUP_FULLY_BUSY:
        // Linux: avg_load is 0 below overloaded, so the first is kept if it is SMT. A fully busy SMT group arises only
        // with a delayed thread queued (two runnable make it smt_balance), so no test shows it.
        if (group->avgLoad < busiest->avgLoad) {
            return false;
        }
        return group->avgLoad != busiest->avgLoad || !balance->found || !busiest->smt;
    case GROUP_HAS_SPARE:
        if (smtVsNonsmt(busiest, balance->found, group)) {
            return !(group->smt && group->runnable <= 1);
        }
        goto hasSpare;
    }
hasSpare:
    if (group->idle > busiest->idle) {
        return false;
    }
    return group->idle != busiest->idle || group->queued > busiest->queued;
}

// Linux's update_sd_lb_stats: each group of the level, the local one apart; the busiest kept; at the top level the
// machine's overload rewritten (set_rd_overloaded), written only when it changes.
static void surveyGroups(struct Balance *balance, bool top) {
    const struct SchedTopology *topology = &balance->cores->topology;
    const struct Domain *domain = balance->domain;
    balance->busiest = (struct GroupStats){.idle = UINT32_MAX};
    bool overloaded = false;
    BITMAP_FOR_EACH(core, domain->span, topology->possible) {
        const uint64_t *span = groupSpan(topology, domain->level, (unsigned)core);
        if (span != nullptr && bitmapNext(span, topology->possible, 0) != core) {
            continue;
        }
        struct GroupStats group = {.first = (unsigned)core, .span = span};
        bool local = groupHolds(&group, balance->queue->number);
        groupStats(balance, &group, local, &overloaded);
        balance->totalLoad += group.load;
        balance->totalCapacity += group.weight * CAPACITY;
        if (local) {
            balance->local = group;
        } else if (pickBusiest(balance, &group)) {
            balance->busiest = group;
            balance->found = true;
        }
    }
    if (top && __atomic_load_n(&balance->cores->overloaded, __ATOMIC_RELAXED) != overloaded) {
        __atomic_store_n(&balance->cores->overloaded, overloaded, __ATOMIC_RELAXED);
    }
}

// Linux's sibling_imbalance: threads spread so each group's per-core count evens out.
static uint64_t siblingImbalance(const struct Balance *balance) {
    const struct GroupStats *busiest = &balance->busiest;
    const struct GroupStats *local = &balance->local;
    if (busiest->queued == 0) {
        return 0;
    }
    if (busiest->cores == local->cores) {
        return busiest->queued > local->queued ? busiest->queued - local->queued : 0;
    }
    uint64_t scaledBusiest = (uint64_t)local->cores * busiest->queued;
    uint64_t scaledLocal = (uint64_t)busiest->cores * local->queued;
    uint64_t imbalance = scaledBusiest > scaledLocal ? scaledBusiest - scaledLocal : 0;
    imbalance = (2 * imbalance + local->cores + busiest->cores) / (local->cores + busiest->cores);
    if (imbalance <= 1 && local->queued == 0 && busiest->queued > 1) {
        imbalance = 2;
    }
    return imbalance;
}

static uint64_t averageLoad(uint64_t load, uint64_t capacity) {
    return load * CAPACITY / capacity;
}

// Linux's calculate_imbalance, the cases a newly idle core meets.
static void calculateImbalance(struct Balance *balance) {
    struct GroupStats *local = &balance->local;
    const struct GroupStats *busiest = &balance->busiest;
    bool sharesCache = balance->domain->level != SCHED_LEVEL_MACHINE;
    if (busiest->type == GROUP_SMT_BALANCE) {
        balance->migration = MIGRATE_TASK;
        balance->imbalance = 1;
        return;
    }
    if (local->type == GROUP_HAS_SPARE) {
        if (busiest->type > GROUP_FULLY_BUSY && !sharesCache) {
            // Linux's max(capacity, util) - util: the local group's room, in counts.
            uint64_t capacity = local->weight * CAPACITY;
            uint64_t utilisation = local->busy * CAPACITY;
            balance->migration = MIGRATE_UTIL;
            balance->imbalance = (capacity > utilisation ? capacity : utilisation) - utilisation;
            if (balance->imbalance == 0) {
                balance->migration = MIGRATE_TASK;
                balance->imbalance = 1;
            }
            return;
        }
        balance->migration = MIGRATE_TASK;
        if (busiest->weight == 1 || busiest->preferSibling) {
            balance->imbalance = siblingImbalance(balance);
        } else {
            balance->imbalance = local->idle > busiest->idle ? local->idle - busiest->idle : 0;
        }
        // Linux's "number of tasks to move": here only 0 or not matters, and no case was found where an imbalance of
        // 1 reaching here comes with a thread free to move, so no test shows it.
        balance->imbalance >>= 1;
        return;
    }
    uint64_t average = averageLoad(balance->totalLoad, balance->totalCapacity);
    if (local->type < GROUP_OVERLOADED) {
        local->avgLoad = averageLoad(local->load, local->weight * CAPACITY);
        if (local->avgLoad >= busiest->avgLoad || local->avgLoad >= average) {
            balance->imbalance = 0;
            return;
        }
    }
    // Unsigned as Linux's: a busiest group below the average wraps, and the minimum is the local side.
    uint64_t fromBusiest = (busiest->avgLoad - average) * (busiest->weight * CAPACITY);
    uint64_t toLocal = (average - local->avgLoad) * (local->weight * CAPACITY);
    balance->migration = MIGRATE_LOAD;
    balance->imbalance = (fromBusiest < toLocal ? fromBusiest : toLocal) / CAPACITY;
}

// Linux's sched_balance_find_src_group for a newly idle core: whether the busiest group is worth pulling from, and
// how much (its decision matrix, the rows a group of threads reaches).
static bool findSourceGroup(struct Balance *balance, bool top) {
    surveyGroups(balance, top);
    const struct GroupStats *local = &balance->local;
    const struct GroupStats *busiest = &balance->busiest;
    if (!balance->found || local->type > busiest->type) {
        return false;
    }
    if (local->type == GROUP_OVERLOADED) {
        unsigned percent = balance->domain->level == SCHED_LEVEL_SMT ? PLACE_IMBALANCE_SIBLINGS : PLACE_IMBALANCE;
        uint64_t average = averageLoad(balance->totalLoad, balance->totalCapacity);
        if (local->avgLoad >= busiest->avgLoad || local->avgLoad >= average ||
            100 * busiest->avgLoad <= percent * local->avgLoad) {
            return false;
        }
    }
    // The checks after this are Linux's, kept though no result shows them: a group they stop has a sibling imbalance
    // of 1 at most, which the halving in calculateImbalance makes 0 anyway (they matter to NUMA levels, which prefer
    // no siblings); an smt_balance group they let through has a sibling imbalance of 2, which forces it anyway, and
    // the same move (one thread) follows from either branch of calculateImbalance.
    bool force = busiest->preferSibling && local->type == GROUP_HAS_SPARE && siblingImbalance(balance) > 1;
    if (!force && busiest->type != GROUP_OVERLOADED) {
        bool smtToPlain = busiest->type == GROUP_SMT_BALANCE && smtVsNonsmt(local, true, busiest);
        if (!smtToPlain && busiest->weight > 1 && local->idle <= busiest->idle + 1) {
            return false;
        }
        if (!smtToPlain && busiest->runnable == 1) {
            return false;
        }
    }
    calculateImbalance(balance);
    return balance->imbalance != 0;
}

// Linux's sched_balance_find_src_rq: the busiest group's queue to pull from, by the migration's measure.
static struct RunQueue *findSourceQueue(const struct Balance *balance) {
    struct RunQueue *busiest = nullptr;
    uint64_t busiestMeasure = 0;
    GROUP_FOR_EACH(core, balance, &balance->busiest) {
        struct RunQueue *queue = balance->cores->queues[core];
        unsigned runnable = runnableOf(queue);
        if (runnable == 0) {
            continue;
        }
        uint64_t measure = runnable;
        if (balance->migration == MIGRATE_LOAD) {
            measure = __atomic_load_n(&queue->fair.load, __ATOMIC_RELAXED);
            if (runnable == 1 && measure > balance->imbalance) {
                continue;
            }
        } else if (balance->migration == MIGRATE_UTIL) {
            if (runnable <= 1) {
                continue;
            }
            measure = CAPACITY;
        }
        if (measure > busiestMeasure) {
            busiestMeasure = measure;
            busiest = queue;
        }
    }
    return busiest;
}

// Linux's task_hot: run within the migration cost on a core not sharing this one's (SMT siblings share their
// caches), or the next buddy of a queue this core would share; never a SCHED_IDLE thread.
static bool taskHot(const struct Balance *balance, const struct RunQueue *source, const struct FairEntity *entity,
                    uint64_t now) {
    if (entity->idlePolicy || balance->domain->level == SCHED_LEVEL_SMT) {
        return false;
    }
    if (balance->queue->fair.queued != 0 && entity == source->fair.next) {
        return true;
    }
    return (int64_t)(now - entity->execStart) < (int64_t)BALANCE_MIGRATION_COST_NS;
}

static struct Thread *threadOf(struct FairEntity *entity) {
    return (struct Thread *)((char *)entity - offsetof(struct Thread, fair));
}

// Linux's can_migrate_task for a newly idle core, both locks held. A bound thread is Linux's per-CPU kthread or its
// affinity to one core: either leaves allPinned set.
static bool canMigrate(const struct Balance *balance, const struct RunQueue *source, struct Thread *thread,
                       uint64_t now, bool *allPinned) {
    const struct FairEntity *entity = &thread->fair;
    if (entity->delayed) {
        return false;
    }
    // Linux's task_is_ineligible_on_dst_cpu: lag carries over, so it would be ineligible here too. For a newly idle
    // core only after another queued a thread here meanwhile, so no test sees it.
    if (balance->queue->fair.queued != 0 && !fairEligible(&source->fair, entity)) {
        return false;
    }
    if (thread->pinned) {
        return false;
    }
    *allPinned = false;
    if (thread == source->current || __atomic_load_n(&thread->onCore, __ATOMIC_RELAXED)) {
        return false;
    }
    return !taskHot(balance, source, entity, now);
}

// Linux's detach_tasks then attach_tasks with CONFIG_PREEMPTION, both locks held: one thread at most, from the
// coldest end, those left moved to the front; never the last thread.
static bool pullOne(const struct Balance *balance, struct RunQueue *source, bool *allPinned) {
    struct RunQueue *queue = balance->queue;
    unsigned queued = source->fair.queued;
    if (queued <= 1) {
        *allPinned = false;
        return false;
    }
    uint64_t now = timeNow(source);
    unsigned loops = queued < BALANCE_NR_MIGRATE ? queued : BALANCE_NR_MIGRATE;
    for (unsigned loop = 0; loop < loops && source->fair.queued > 1; loop++) {
        struct FairEntity *entity = fairColdest(&source->fair);
        struct Thread *thread = threadOf(entity);
        bool fits = balance->migration != MIGRATE_LOAD || entity->weight <= balance->imbalance;
        if (canMigrate(balance, source, thread, now, allPinned) && fits) {
            fairMigrate(&source->fair, &queue->fair, entity, now);
            // Atomic: a waker reads it before taking the lock it names (sched/thread.c's wakeQueued).
            __atomic_store_n(&thread->queue, queue, __ATOMIC_RELAXED);
            // Linux's attach_task asks the running thread here to give way: this core is in its pick already.
            return true;
        }
        fairRequeueTried(&source->fair, entity);
    }
    return false;
}

// Both queues' locks, the lower core's first, as Linux's double_rq_lock, so two cores pulling from each other never
// wait on each other; interrupts are off. Only cores racing show it, no single-threaded test.
static void lockPair(struct RunQueue *one, struct RunQueue *other) {
    bool oneFirst = one->number < other->number;
    spinLock(oneFirst ? &one->lock : &other->lock);
    spinLock(oneFirst ? &other->lock : &one->lock);
}

static void unlockPair(struct RunQueue *one, struct RunQueue *other) {
    spinUnlock(&one->lock);
    spinUnlock(&other->lock);
}

// Whether every core still in the balance is in the local group: nothing is left to pull from. For speed only: a
// survey of nothing finds no busiest group either.
static bool onlyLocalLeft(const struct Balance *balance) {
    BITMAP_FOR_EACH(core, balance->domain->span, balance->cores->topology.possible) {
        if (!bitmapTest(balance->excluded, core) && !groupHolds(&balance->local, (unsigned)core)) {
            return false;
        }
    }
    return true;
}

// Linux's sched_balance_rq for CPU_NEWLY_IDLE, this core's lock not held: a queue whose threads are all bound is
// ruled out and the level surveyed again (LBF_ALL_PINNED).
static bool balanceLevel(struct SchedCores *cores, struct RunQueue *queue, const struct Domain *domain, bool top) {
    uint64_t *excluded = cores->balanceMasks + queue->number * bitmapWords(cores->topology.possible);
    for (size_t word = 0; word < bitmapWords(cores->topology.possible); word++) {
        excluded[word] = 0;
    }
    for (;;) {
        struct Balance balance = {.cores = cores, .queue = queue, .domain = domain, .excluded = excluded};
        if (!findSourceGroup(&balance, top)) {
            return false;
        }
        struct RunQueue *source = findSourceQueue(&balance);
        if (source == nullptr || queuedOf(source) <= 1) {
            return false;
        }
        bool allPinned = true;
        lockPair(queue, source);
        bool pulled = pullOne(&balance, source, &allPinned);
        unlockPair(queue, source);
        if (pulled) {
            return true;
        }
        bitmapSet(excluded, source->number);
        if (!allPinned || onlyLocalLeft(&balance)) {
            return false;
        }
    }
}

// Linux's update_newidle_cost without a cost: 253/256 for each second since the last decay, as Linux's periodic
// balance decays once a second; the core's worst whole cost then follows, at least the migration cost.
static void decayCosts(struct RunQueueIdle *idle, uint64_t now) {
    bool decayed = false;
    uint64_t sum = 0;
    for (unsigned level = 0; level < SCHED_LEVELS; level++) {
        uint64_t steps = (now - idle->levelDecay[level]) / BALANCE_DECAY_NS;
        if (steps != 0) {
            idle->levelDecay[level] = now;
            decayed = true;
        }
        for (uint64_t step = 0; step < steps && idle->levelCost[level] != 0; step++) {
            idle->levelCost[level] =
                step < DECAY_STEPS_MAX ? idle->levelCost[level] * BALANCE_DECAY_KEEP / BALANCE_DECAY_SCALE : 0;
        }
        sum += idle->levelCost[level];
    }
    if (decayed) {
        idle->maxCost = sum > BALANCE_MIGRATION_COST_NS ? sum : BALANCE_MIGRATION_COST_NS;
    }
}

void balanceInit(struct RunQueue *queue) {
    queue->newIdle = (struct RunQueueIdle){
        .average = 2 * BALANCE_MIGRATION_COST_NS,
        .maxCost = BALANCE_MIGRATION_COST_NS,
    };
}

bool balanceNewIdle(struct RunQueue *queue) {
    struct RunQueueIdle *idle = &queue->newIdle;
    // Linux's ttwu_pending: a thread is on its way here.
    if (!lockFreeEmpty(&queue->wakeList)) {
        return false;
    }
    uint64_t start = timeNow(queue);
    idle->stamp = start;
    struct SchedCores *cores = __atomic_load_n(&queue->cores, __ATOMIC_ACQUIRE);
    struct Domain domains[SCHED_LEVELS];
    unsigned count = cores != nullptr ? domainsOf(&cores->topology, queue->number, domains) : 0;
    decayCosts(idle, start);
    // The first level's cost is checked again by the loop: Linux's check here saves letting the lock go, for speed.
    if (count == 0 || !__atomic_load_n(&cores->overloaded, __ATOMIC_RELAXED) ||
        idle->average < idle->levelCost[domains[0].level]) {
        return false;
    }
    spinUnlock(&queue->lock);
    uint64_t spent = 0;
    bool pulled = false;
    for (unsigned index = 0; index < count && !pulled; index++) {
        enum SchedLevel level = domains[index].level;
        if (idle->average < spent + idle->levelCost[level]) {
            break;
        }
        pulled = balanceLevel(cores, queue, &domains[index], index == count - 1);
        uint64_t end = timeNow(queue);
        uint64_t cost = end - start;
        spent += cost;
        start = end;
        if (cost > idle->levelCost[level]) {
            idle->levelCost[level] = cost;
            idle->levelDecay[level] = end;
        }
    }
    spinLock(&queue->lock);
    if (spent > idle->maxCost) {
        idle->maxCost = spent;
    }
    // Linux: "a task could have been enqueued in the meantime. Since we're not going idle, pretend we pulled a task".
    // Only another core racing this one shows it.
    pulled |= queue->fair.queued != 0;
    if (pulled) {
        idle->stamp = 0;
    }
    return pulled;
}

void balanceIdleEnds(struct RunQueue *queue, uint64_t now) {
    struct RunQueueIdle *idle = &queue->newIdle;
    if (idle->stamp == 0) {
        return;
    }
    int64_t difference = (int64_t)(now - idle->stamp) - (int64_t)idle->average;
    idle->average += (uint64_t)(difference / AVERAGE_WEIGHT);
    if (idle->average > 2 * idle->maxCost) {
        idle->average = 2 * idle->maxCost;
    }
    idle->stamp = 0;
}

void balanceQueuedSecond(const struct RunQueue *queue) {
    struct SchedCores *cores = __atomic_load_n(&queue->cores, __ATOMIC_ACQUIRE);
    if (cores != nullptr && !__atomic_load_n(&cores->overloaded, __ATOMIC_RELAXED)) {
        __atomic_store_n(&cores->overloaded, true, __ATOMIC_RELAXED);
    }
}
