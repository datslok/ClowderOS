// The pull before idling and an idle core's balance (sched/balance.h): Linux's sched_balance_newidle,
// sched_balance_domains and what an idle core, newly or not, reaches of sched_balance_rq, each function named after
// the Linux one it follows. Both reach the same group and imbalance cases: Linux's checks there ask only whether the
// core is idle (env->idle), not how.
#include "sched/balance.h"

#include "arch/interrupt_flag.h"
#include "lib/bitmap.h"

// Linux's group types (enum group_type) in its order, those an idle core meets: a busier type is pulled from
// first.
enum GroupType { GROUP_HAS_SPARE, GROUP_FULLY_BUSY, GROUP_SMT_BALANCE, GROUP_OVERLOADED };

// Linux's enum migration_type: what the imbalance counts.
enum Migration { MIGRATE_LOAD, MIGRATE_UTIL, MIGRATE_TASK };

// Linux's enum cpu_idle_type, the two balances built: an idle core's periodic one (done for it by the kicked core,
// sched/nohz.h), and a core's pull as it goes idle.
enum CpuIdleType { CPU_IDLE, CPU_NEWLY_IDLE };

// Linux's sd_init: failed balances after which a cache-hot thread moves anyway (none between a core's threads, which
// share their caches; NUMA's 2 left for its levels).
static constexpr unsigned CACHE_NICE_TRIES[SCHED_LEVELS] = {0, 1, 1};

// Linux's MAX_PINNED_INTERVAL: a level whose threads were all bound backs off up to this many ms.
static constexpr uint32_t MAX_PINNED_INTERVAL_MS = 512;
// Linux's max_load_balance_interval, HZ*num_online_cpus()/10: a tenth of a second for each core online.
static constexpr uint32_t MAX_INTERVAL_PER_CORE_MS = 100;
static constexpr uint64_t MS_NS = 1'000'000;
// Linux's sched_balance_newidle starts its next balance a second on (jiffies + HZ).
static constexpr uint64_t NEWIDLE_NEXT_NS = 1'000'000'000;
// Linux's sched_balance_domains starts it a minute on (60*HZ).
static constexpr uint64_t IDLE_NEXT_NS = 60'000'000'000;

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

// A group's measures, Linux's sg_lb_stats: its cores' PELT load, util (sched/fair.h's fairCoreUtil) and runnable
// averages summed; queued is sum_nr_running (delayed threads included), runnable sum_h_nr_runnable. Its capacity is
// a core's, SCHED_CAPACITY_SCALE, for each core (every core alike until asymmetric cores).
struct GroupStats {
    unsigned first;
    const uint64_t *span;
    uint64_t load;
    uint64_t avgLoad;
    uint64_t util;
    uint64_t runnableAverage;
    uint64_t capacity;
    unsigned queued;
    unsigned runnable;
    unsigned idle;
    unsigned weight;
    unsigned cores;
    // The flags of the lowest level spanning the group, as Linux's sg->flags (cleared for a group of one core): one
    // core's threads (SD_SHARE_CPUCAPACITY); SD_PREFER_SIBLING, on every level but NUMA's.
    bool smt;
    bool preferSibling;
    enum GroupType type;
};

// One balance at one level, Linux's lb_env and sd_lb_stats: for queue's core (dst_cpu), done by this core.
struct Balance {
    struct SchedCores *cores;
    struct RunQueue *queue;
    const struct Domain *domain;
    enum CpuIdleType idle;
    // The time the queues' averages are read as of: the level's start.
    uint64_t now;
    // The level's failed balances so far, Linux's nr_balance_failed.
    unsigned failed;
    // Cores ruled out, possible bits (Linux's env->cpus, inverted).
    uint64_t *excluded;
    // Every thread looked at was bound (LBF_ALL_PINNED).
    bool allPinned;
    // Threads queued for queue's core as the pull began: Linux detaches every thread it moves before attaching any,
    // so its checks of the core balanced for never see the threads moved.
    unsigned destQueued;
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

static uint64_t averageLoad(uint64_t load, uint64_t capacity) {
    return load * SCHED_CAPACITY_SCALE / capacity;
}

// Linux's sd->imbalance_pct, the margin a level tolerates: 110% between a core's threads, 117% above.
static unsigned imbalancePercent(const struct Domain *domain) {
    return domain->level == SCHED_LEVEL_SMT ? PLACE_IMBALANCE_SIBLINGS : PLACE_IMBALANCE;
}

// Linux's group_is_overloaded: more threads than cores, and util or runnable past the capacity by the margin.
static bool overloadedBy(const struct GroupStats *group, unsigned percent) {
    if (group->queued <= group->weight) {
        return false;
    }
    return group->capacity * 100 < group->util * percent || group->capacity * percent < group->runnableAverage * 100;
}

// Linux's group_has_capacity: fewer threads than cores, or runnable within the margin and util under it. Its margins
// show only between a group holding as many threads as cores and others; there, an idle core's balance finds a
// waiting thread only when one core holds two.
static bool hasCapacity(const struct GroupStats *group, unsigned percent) {
    if (group->queued < group->weight) {
        return true;
    }
    if (group->capacity * percent < group->runnableAverage * 100) {
        return false;
    }
    return group->capacity * 100 > group->util * percent;
}

// Linux's group_classify, the types an idle core meets; an SMT group of a core with two threads runnable is
// smt_balance. Its "two" no result shows here: a core of one thread has none waiting, so an idle core pulls nothing
// from it either way.
static enum GroupType classify(const struct GroupStats *group, bool local, unsigned percent) {
    if (overloadedBy(group, percent)) {
        return GROUP_OVERLOADED;
    }
    if (!local && group->smt && group->runnable > 1) {
        return GROUP_SMT_BALANCE;
    }
    return hasCapacity(group, percent) ? GROUP_HAS_SPARE : GROUP_FULLY_BUSY;
}

// Linux's update_sg_lb_stats: the group's measures read without locks, as Linux's, each core's averages as of now
// (sched/fair.h's fairLoadAt); the root's overload seen on the way.
static void groupStats(const struct Balance *balance, struct GroupStats *group, bool local, bool *overloaded) {
    const struct SchedTopology *topology = &balance->cores->topology;
    GROUP_FOR_EACH(core, balance, group) {
        const struct RunQueue *queue = balance->cores->queues[core];
        struct FairLoad pelt = fairLoadAt(&queue->fair, balance->now);
        unsigned queued = queuedOf(queue);
        group->load += pelt.average.loadAvg;
        group->util += fairCoreUtil(&pelt, false);
        group->runnableAverage += pelt.average.runnableAvg;
        group->queued += queued;
        group->runnable += runnableOf(queue);
        if (queued == 0 && schedCoreIdle(balance->cores, (unsigned)core)) {
            group->idle++;
            continue;
        }
        *overloaded |= queued > 1;
    }
    group->weight = group->span != nullptr ? (unsigned)bitmapCount(group->span, topology->possible) : 1;
    group->capacity = group->weight * SCHED_CAPACITY_SCALE;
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
    group->type = classify(group, local, imbalancePercent(balance->domain));
    if (group->type == GROUP_OVERLOADED) {
        group->avgLoad = averageLoad(group->load, group->capacity);
    }
}

// Linux's smt_vs_nonsmt_groups.
static bool smtVsNonsmt(const struct GroupStats *one, bool oneFound, const struct GroupStats *other) {
    return oneFound && one->smt != other->smt;
}

// Linux's update_sd_pick_busiest, the cases an idle core meets.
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
        balance->totalCapacity += group.capacity;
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

// Linux's calculate_imbalance, the cases an idle core meets.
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
            // Linux's max(capacity, util) - util: the local group's room.
            balance->migration = MIGRATE_UTIL;
            balance->imbalance = (local->capacity > local->util ? local->capacity : local->util) - local->util;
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
        local->avgLoad = averageLoad(local->load, local->capacity);
        if (local->avgLoad >= busiest->avgLoad || local->avgLoad >= average) {
            balance->imbalance = 0;
            return;
        }
    }
    // Unsigned as Linux's: a busiest group below the average wraps, and the minimum is the local side.
    uint64_t fromBusiest = (busiest->avgLoad - average) * busiest->capacity;
    uint64_t toLocal = (average - local->avgLoad) * local->capacity;
    balance->migration = MIGRATE_LOAD;
    balance->imbalance = (fromBusiest < toLocal ? fromBusiest : toLocal) / SCHED_CAPACITY_SCALE;
}

// Linux's sched_balance_find_src_group for an idle core: whether the busiest group is worth pulling from, and
// how much (its decision matrix, the rows a group of threads reaches).
static bool findSourceGroup(struct Balance *balance, bool top) {
    surveyGroups(balance, top);
    const struct GroupStats *local = &balance->local;
    const struct GroupStats *busiest = &balance->busiest;
    if (!balance->found || local->type > busiest->type) {
        return false;
    }
    if (local->type == GROUP_OVERLOADED) {
        unsigned percent = imbalancePercent(balance->domain);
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

// Linux's sched_balance_find_src_rq: the busiest group's queue to pull from, by the migration's measure: PELT's load,
// its util boosted by runnable (contention shows as runnable above util), or its runnable threads.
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
            measure = fairLoadAt(&queue->fair, balance->now).average.loadAvg;
            if (runnable == 1 && measure > balance->imbalance) {
                continue;
            }
        } else if (balance->migration == MIGRATE_UTIL) {
            if (runnable <= 1) {
                continue;
            }
            struct FairLoad pelt = fairLoadAt(&queue->fair, balance->now);
            measure = fairCoreUtil(&pelt, true);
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
    if (balance->destQueued != 0 && entity == source->fair.next) {
        return true;
    }
    return (int64_t)(now - entity->execStart) < (int64_t)BALANCE_MIGRATION_COST_NS;
}

static struct Thread *threadOf(struct FairEntity *entity) {
    return (struct Thread *)((char *)entity - offsetof(struct Thread, fair));
}

// Linux's can_migrate_task, both locks held. A bound thread is Linux's per-CPU kthread or its affinity to one core:
// either leaves allPinned set. A cache-hot thread moves once the level failed more than its cache_nice_tries.
static bool canMigrate(struct Balance *balance, const struct RunQueue *source, struct Thread *thread, uint64_t now) {
    const struct FairEntity *entity = &thread->fair;
    if (entity->delayed) {
        return false;
    }
    // Linux's task_is_ineligible_on_dst_cpu, until the level fails once: lag carries over, so it would be ineligible
    // here too. Only once a thread is queued on the core balanced for: for a newly idle core, after another queued
    // one meanwhile, so no test sees it there.
    if (balance->failed == 0 && balance->destQueued != 0 && !fairEligible(&source->fair, entity)) {
        return false;
    }
    if (thread->pinned) {
        return false;
    }
    balance->allPinned = false;
    if (thread == source->current || __atomic_load_n(&thread->onCore, __ATOMIC_RELAXED)) {
        return false;
    }
    return !taskHot(balance, source, entity, now) || balance->failed > CACHE_NICE_TRIES[balance->domain->level];
}

// Linux's shr_bound: a shift by at most the bits less one.
static uint64_t shiftBound(uint64_t value, unsigned shift) {
    return value >> (shift < 63 ? shift : 63);
}

// Linux's detach_tasks' measure of entity against the imbalance, taken off it if it fits (each failure halving it):
// its load average (at least 1, so the imbalance always shrinks) for load, its util or util_est for util, one for
// threads. Linux's LB_MIN, skipping loads under 16, is off by default, and so left out.
static bool takeShare(struct Balance *balance, const struct FairEntity *entity) {
    uint64_t amount = 1;
    if (balance->migration == MIGRATE_LOAD) {
        amount = entity->average.loadAvg > 1 ? entity->average.loadAvg : 1;
    } else if (balance->migration == MIGRATE_UTIL) {
        amount = fairThreadUtil(entity);
    }
    if (balance->migration != MIGRATE_TASK && shiftBound(amount, balance->failed) > balance->imbalance) {
        return false;
    }
    // Linux's imbalance is signed and goes below 0, which ends the moves as 0 does here.
    balance->imbalance -= amount < balance->imbalance ? amount : balance->imbalance;
    return true;
}

// Linux's detach_tasks then attach_tasks with CONFIG_PREEMPTION, both locks held: from the coldest end, those left
// moved to the front, never the last thread; a newly idle core takes one, an idle core's balance up to the imbalance.
static unsigned pullThreads(struct Balance *balance, struct RunQueue *source) {
    struct RunQueue *queue = balance->queue;
    unsigned queued = source->fair.queued;
    if (queued <= 1) {
        balance->allPinned = false;
        return 0;
    }
    uint64_t now = timeNow(source);
    unsigned loops = queued < BALANCE_NR_MIGRATE ? queued : BALANCE_NR_MIGRATE;
    unsigned moved = 0;
    balance->destQueued = queue->fair.queued;
    for (unsigned loop = 0; loop < loops && source->fair.queued > 1 && balance->imbalance != 0; loop++) {
        struct FairEntity *entity = fairColdest(&source->fair);
        struct Thread *thread = threadOf(entity);
        if (!canMigrate(balance, source, thread, now) || !takeShare(balance, entity)) {
            fairRequeueTried(&source->fair, entity);
            continue;
        }
        fairMigrate(&source->fair, &queue->fair, entity, now);
        // Atomic: a waker reads it before taking the lock it names (sched/thread.c's wakeQueued).
        __atomic_store_n(&thread->queue, queue, __ATOMIC_RELAXED);
        moved++;
        // Linux: "NEWIDLE balancing is a source of latency, so preemptible kernels will stop after the first task";
        // that core is in its pick already, so nothing asks it to give way.
        if (balance->idle == CPU_NEWLY_IDLE) {
            break;
        }
        runQueueAttach(queue, thread);
    }
    return moved;
}

// Both queues' locks, the lower core's first, as Linux's double_rq_lock, so two cores pulling from each other never
// wait on each other; interrupts off while held, as the idle balance runs with them on. Only cores racing show it, no
// single-threaded test.
static uint64_t lockPair(struct RunQueue *one, struct RunQueue *other) {
    uint64_t flags = cpuInterruptsSave();
    bool oneFirst = one->number < other->number;
    spinLock(oneFirst ? &one->lock : &other->lock);
    spinLock(oneFirst ? &other->lock : &one->lock);
    return flags;
}

static void unlockPair(struct RunQueue *one, struct RunQueue *other, uint64_t flags) {
    spinUnlock(&one->lock);
    spinUnlock(&other->lock);
    cpuInterruptsRestore(flags);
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

// Linux's should_we_balance: a newly idle core balances unless a thread came meanwhile (it stops there, for the
// wake's latency); for an idle core, one core of its group does, the group's first idle core whose own core is wholly
// idle (above a core's own threads), else its first idle thread, else its first core.
static bool shouldWeBalance(const struct Balance *balance) {
    const struct RunQueue *queue = balance->queue;
    if (balance->idle == CPU_NEWLY_IDLE) {
        return queue->fair.queued == 0 && lockFreeEmpty(&queue->wakeList);
    }
    const struct SchedTopology *topology = &balance->cores->topology;
    const uint64_t *span = groupSpan(topology, balance->domain->level, queue->number);
    const struct GroupStats local = {
        .first = span != nullptr ? (unsigned)bitmapNext(span, topology->possible, 0) : queue->number,
        .span = span,
    };
    bool wholeCores = topology->smt && balance->domain->level != SCHED_LEVEL_SMT;
    unsigned idleThread = topology->possible;
    GROUP_FOR_EACH(core, balance, &local) {
        if (!schedCoreIdle(balance->cores, (unsigned)core)) {
            continue;
        }
        if (wholeCores && !schedSiblingsIdle(balance->cores, (unsigned)core)) {
            idleThread = idleThread < topology->possible ? idleThread : (unsigned)core;
            continue;
        }
        return core == queue->number;
    }
    if (idleThread < topology->possible) {
        return idleThread == queue->number;
    }
    return local.first == queue->number;
}

// What a level's balance did: threads moved; none though the level was unbalanced (Linux's out_unbalanced); or
// balanced, every thread bound or not (out_balanced, out_all_pinned); stop, no level above balanced for this core.
struct LevelOutcome {
    unsigned moved;
    bool unbalanced;
    bool allPinned;
    bool stop;
};

// Linux's sched_balance_rq, queue's lock not held: a queue whose threads are all bound is ruled out and the level
// surveyed again (LBF_ALL_PINNED). self is the core balancing, whose scratch map it uses; the averages are read as of
// now. Linux's group_imbalance and LBF_DST_PINNED follow affinity masks, not built.
static struct LevelOutcome balanceLevel(struct RunQueue *self, struct RunQueue *queue, const struct Domain *domain,
                                        enum CpuIdleType idle, bool top, uint64_t now) {
    struct SchedCores *cores = __atomic_load_n(&queue->cores, __ATOMIC_ACQUIRE);
    uint64_t *excluded = cores->balanceMasks + self->number * bitmapWords(cores->topology.possible);
    for (size_t word = 0; word < bitmapWords(cores->topology.possible); word++) {
        excluded[word] = 0;
    }
    unsigned failed = __atomic_load_n(&queue->balance.failed[domain->level], __ATOMIC_RELAXED);
    bool allPinned = false;
    for (;;) {
        struct Balance balance = {
            .cores = cores,
            .queue = queue,
            .domain = domain,
            .idle = idle,
            .now = now,
            .failed = failed,
            .excluded = excluded,
        };
        if (!shouldWeBalance(&balance)) {
            return (struct LevelOutcome){.allPinned = allPinned, .stop = true};
        }
        if (!findSourceGroup(&balance, top)) {
            return (struct LevelOutcome){.allPinned = allPinned};
        }
        struct RunQueue *source = findSourceQueue(&balance);
        if (source == nullptr) {
            return (struct LevelOutcome){.allPinned = allPinned};
        }
        if (queuedOf(source) <= 1) {
            return (struct LevelOutcome){.unbalanced = true};
        }
        balance.allPinned = true;
        uint64_t flags = lockPair(queue, source);
        unsigned moved = pullThreads(&balance, source);
        unlockPair(queue, source, flags);
        allPinned = balance.allPinned;
        if (moved != 0) {
            return (struct LevelOutcome){.moved = moved, .unbalanced = true};
        }
        if (!allPinned) {
            return (struct LevelOutcome){.unbalanced = true};
        }
        bitmapSet(excluded, source->number);
        if (onlyLocalLeft(&balance)) {
            return (struct LevelOutcome){.allPinned = true};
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
    queue->balance = (struct RunQueueBalance){};
}

// Linux's get_sd_balance_interval for an idle core, in ns: the level's interval (its cores in ms until first
// changed, Linux's min_interval), at least a jiffy and at most a tenth of a second for each core online.
static uint64_t intervalOf(const struct RunQueue *queue, const struct SchedCores *cores, const struct Domain *domain) {
    uint64_t interval = __atomic_load_n(&queue->balance.interval[domain->level], __ATOMIC_RELAXED);
    if (interval == 0) {
        interval = bitmapCount(domain->span, cores->topology.possible);
    }
    uint64_t most = MAX_INTERVAL_PER_CORE_MS * bitmapCount(cores->topology.online, cores->topology.possible);
    interval = interval < most ? interval : most;
    return (interval > 1 ? interval : 1) * MS_NS;
}

// Linux's update_next_balance: next brought forward to when the level is due again.
static void nextBalance(const struct RunQueue *queue, const struct SchedCores *cores, const struct Domain *domain,
                        uint64_t *next) {
    uint64_t due =
        __atomic_load_n(&queue->balance.last[domain->level], __ATOMIC_RELAXED) + intervalOf(queue, cores, domain);
    *next = due < *next ? due : *next;
}

// queue's next balance brought forward to next, Linux's "move the next balance forward".
static void bringForward(struct RunQueue *queue, uint64_t next) {
    if (next < __atomic_load_n(&queue->balance.next, __ATOMIC_RELAXED)) {
        __atomic_store_n(&queue->balance.next, next, __ATOMIC_RELAXED);
    }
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
    if (count == 0) {
        return false;
    }
    uint64_t next = start + NEWIDLE_NEXT_NS;
    // The first level's cost is checked again by the loop: Linux's check here saves letting the lock go, for speed.
    if (!__atomic_load_n(&cores->overloaded, __ATOMIC_RELAXED) || idle->average < idle->levelCost[domains[0].level]) {
        nextBalance(queue, cores, &domains[0], &next);
        bringForward(queue, next);
        return false;
    }
    spinUnlock(&queue->lock);
    uint64_t spent = 0;
    bool pulled = false;
    for (unsigned index = 0; index < count; index++) {
        enum SchedLevel level = domains[index].level;
        nextBalance(queue, cores, &domains[index], &next);
        if (idle->average < spent + idle->levelCost[level]) {
            break;
        }
        struct LevelOutcome outcome =
            balanceLevel(queue, queue, &domains[index], CPU_NEWLY_IDLE, index == count - 1, start);
        pulled = outcome.moved != 0;
        uint64_t end = timeNow(queue);
        uint64_t cost = end - start;
        spent += cost;
        start = end;
        if (cost > idle->levelCost[level]) {
            idle->levelCost[level] = cost;
            idle->levelDecay[level] = end;
        }
        if (pulled || outcome.stop) {
            break;
        }
    }
    spinLock(&queue->lock);
    if (spent > idle->maxCost) {
        idle->maxCost = spent;
    }
    // Linux: "a task could have been enqueued in the meantime. Since we're not going idle, pretend we pulled a task".
    // Only another core racing this one shows it.
    pulled |= queue->fair.queued != 0;
    bringForward(queue, next);
    if (pulled) {
        idle->stamp = 0;
    }
    return pulled;
}

// Linux's sched_balance_rq's ending for an idle core: a move or an imbalance resets the level's interval to its
// least, a failure to move is counted; a balanced level's failures end, its interval doubled up to twice its cores
// (or 512 ms, if every thread was bound).
static void levelOutcome(struct RunQueue *queue, const struct SchedCores *cores, const struct Domain *domain,
                         struct LevelOutcome outcome) {
    enum SchedLevel level = domain->level;
    uint32_t *failed = &queue->balance.failed[level];
    uint32_t *interval = &queue->balance.interval[level];
    if (outcome.unbalanced) {
        __atomic_store_n(failed, outcome.moved != 0 ? 0 : __atomic_load_n(failed, __ATOMIC_RELAXED) + 1,
                         __ATOMIC_RELAXED);
        __atomic_store_n(interval, 0, __ATOMIC_RELAXED);
        return;
    }
    __atomic_store_n(failed, 0, __ATOMIC_RELAXED);
    uint32_t least = (uint32_t)bitmapCount(domain->span, cores->topology.possible);
    uint32_t now = __atomic_load_n(interval, __ATOMIC_RELAXED);
    now = now != 0 ? now : least;
    if ((outcome.allPinned && now < MAX_PINNED_INTERVAL_MS) || now < 2 * least) {
        __atomic_store_n(interval, 2 * now, __ATOMIC_RELAXED);
    }
}

uint64_t balanceIdleCore(struct RunQueue *self, struct RunQueue *queue, uint64_t now) {
    struct SchedCores *cores = __atomic_load_n(&queue->cores, __ATOMIC_ACQUIRE);
    struct Domain domains[SCHED_LEVELS];
    unsigned count = domainsOf(&cores->topology, queue->number, domains);
    uint64_t next = now + IDLE_NEXT_NS;
    for (unsigned index = 0; index < count; index++) {
        const struct Domain *domain = &domains[index];
        uint64_t *last = &queue->balance.last[domain->level];
        if (now >= __atomic_load_n(last, __ATOMIC_RELAXED) + intervalOf(queue, cores, domain)) {
            struct LevelOutcome outcome = balanceLevel(self, queue, domain, CPU_IDLE, index == count - 1, now);
            levelOutcome(queue, cores, domain, outcome);
            __atomic_store_n(last, now, __ATOMIC_RELAXED);
            // Linux goes on above as a busy core (CPU_NOT_IDLE) once a thread moved here: that balance is its own
            // roadmap line, so the levels above wait for this core's next idle.
            if (outcome.stop || outcome.moved != 0) {
                nextBalance(queue, cores, domain, &next);
                break;
            }
        }
        nextBalance(queue, cores, domain, &next);
    }
    __atomic_store_n(&queue->balance.next, next, __ATOMIC_RELAXED);
    return next;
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
