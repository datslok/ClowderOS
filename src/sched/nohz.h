// The kick to an idle core, Linux's NOHZ idle balancing (kernel/sched/fair.c; docs/architecture/sched-balance.md): no
// idle core has a tick, so none balances itself; a core with threads waiting (its slice timer's expiry, at most once
// a millisecond for the whole machine) kicks one idle core, a wholly idle core first, and that core balances for every
// idle core due one, itself last, from its idle loop. Idle cores cost nothing; the check costs only overloaded cores.
// Pure: the clock, the interrupt and the topology come through the queues.
//
// Differs from Linux: every idle core is marked, as none has a tick; a core going idle brings the machine's next
// balance forward to its own instead of Linux's NOHZ_NEXT_KICK, an interrupt to an idle core only to recompute it.
// Until their roadmap lines: no blocked-load updates (NOHZ_STATS_KICK, with PELT); no kick for 2+ busy cores in a
// cache (with active balance), for reduced capacity, asymmetric packing or misfit threads.
#pragma once

#include "sched/thread.h"

// Linux's jiffy at HZ 1000: the kick check runs at most once in it, machine-wide.
static constexpr uint64_t NOHZ_KICK_SPACING_NS = 1'000'000;

// Linux's nohz_balance_enter_idle, as queue's core switches to its idle thread (its lock held): marked in the
// machine's idle map once until its next kick check, the machine's next balance brought forward to its own.
void nohzEnterIdle(struct RunQueue *queue);

// Linux's nohz_balancer_kick, from queue's own slice timer at now, its lock let go: queue's core leaves the idle map;
// if a balance is due, an idle core is waiting and queue holds two threads or more, an idle core is kicked.
void nohzBalancerKick(struct RunQueue *queue, uint64_t now);

// Linux's nohz_csd_func, in the kick's interrupt on queue's core, its lock held: the balance marked for the idle loop
// if the core is idle, else dropped.
void nohzKicked(struct RunQueue *queue);

// Linux's SCHED_SOFTIRQ for a kicked core, from queue's idle loop with interrupts off: a marked balance runs with
// interrupts on and preemption held off, for every idle core due (_nohz_idle_balance); a thread it pulled here runs
// as preemption is let go. Interrupts are off again on return.
void nohzIdle(struct RunQueue *queue);
