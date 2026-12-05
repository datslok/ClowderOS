// The pull before idling, Linux's sched_balance_newidle (kernel/sched/fair.c; docs/architecture/sched-cores.md): a
// core about to run its idle thread looks for a waiting thread on a busier core and takes one, level by level (its
// core's threads, its last-level cache, the machine), each level only while the core's average idle time exceeds what
// balancing it has cost. And an idle core's periodic balance, done for it by the core kicked (sched/nohz.h): the same
// levels, each once its interval has passed, moving threads up to the imbalance. Pure: the queues' locks, the clock
// and the topology come through the queues.
//
// Differs from Linux, until their roadmap lines: groups are weighed by their threads, not PELT's utilisation (a group
// is overloaded with more threads than cores, has spare room with fewer), so the util and load cases reduce to counts
// and queued weights; no affinity masks but a thread bound to one core; no NUMA, asymmetric cores, misfit or
// SCHED_IDLE-only queues; no NI_RANDOM dice on the success rate (measure first); a delayed thread is never moved
// (Linux moves one when moving load, migrate_load, which both balances reach; fairMigrate would wake it).
#pragma once

#include "sched/place.h"

// Linux's sysctl_sched_migration_cost: a thread run within it is cache-hot, and the idle average starts at twice it.
static constexpr uint64_t BALANCE_MIGRATION_COST_NS = 500'000;
// Linux's sysctl_sched_nr_migrate: at most this many threads looked at on the busiest queue.
static constexpr unsigned BALANCE_NR_MIGRATE = 32;
// Linux's update_newidle_cost: a level's worst cost decays by 253/256 a second ("~1% per second").
static constexpr uint64_t BALANCE_DECAY_NS = 1'000'000'000;
static constexpr uint64_t BALANCE_DECAY_KEEP = 253;
static constexpr uint64_t BALANCE_DECAY_SCALE = 256;

// The queue's balancing state, at the core's start, as Linux's sched_init.
void balanceInit(struct RunQueue *queue);

// Linux's sched_balance_newidle, from the scheduler with queue's lock held and interrupts off, when its pick found no
// thread: true when a thread is now queued here (pulled, or queued by another core meanwhile), so the pick runs
// again. The lock is let go while it balances, as Linux's; this core's running thread stays on it meanwhile.
bool balanceNewIdle(struct RunQueue *queue);

// Linux's update_rq_avg_idle, as queue's core leaves its idle thread at now: the time idle since the last pull that
// found nothing joins the average, which never exceeds twice the worst balance.
void balanceIdleEnds(struct RunQueue *queue, uint64_t now);

// Linux's sched_balance_domains for CPU_IDLE: idle queue's levels balanced, each once due (its interval since its
// last), as self's core does for it (sched/nohz.h), self's lock not held, at now. Threads moved to queue are attached
// (runQueueAttach). Returns queue's next balance, when its first level is due again, also kept in the queue.
uint64_t balanceIdleCore(struct RunQueue *self, struct RunQueue *queue, uint64_t now);

// Linux's add_nr_running: a queue just reached two threads, so the machine is marked overloaded, worth balancing.
void balanceQueuedSecond(const struct RunQueue *queue);
