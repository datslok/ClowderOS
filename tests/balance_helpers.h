// Run queues of real threads on one Windows thread, for the balance tests (sched/balance.h, sched/nohz.h): eight
// cores in a chosen topology, threads queued on them, the clock and each core's kicks faked.
#pragma once

#include "sched/balance.h"

static constexpr unsigned CORES = 8;
static constexpr unsigned PER_CORE = 5;
static constexpr uint64_t US = 1'000;
static constexpr uint64_t MS = 1'000'000;
static constexpr uint64_t SECOND = 1'000'000'000;

extern struct RunQueue queues[CORES];
extern struct Thread threads[CORES][PER_CORE];
extern struct SchedCores cores;
// The clock, moved by clockStep at each read: what balancing costs.
extern uint64_t clockNs;
extern uint64_t clockStep;
// The kicks each core's queue sent its core's interrupt (RUN_QUEUE_KICK_ bits stay in the queue's kicks).
extern unsigned kicksSent[CORES];

// 4 cores of 2 threads (core n % 4, thread n / 4); cores 0-1 under one cache, 2-3 another.
extern const struct SchedPlace TWO_CACHES[CORES];
// 8 cores of one thread under one cache: one level, each core its own group.
extern const struct SchedPlace PLAIN[CORES];

// Every core idle, none marked idle yet, the clock at 10 s, balancing costing nothing; interrupts off and preemption
// on, as an idle loop runs. stopCores undoes it.
void startCores(const struct SchedPlace places[]);
void stopCores(void);

// core runs its first thread, count - 1 waiting behind it, each of nice; the waiting ones last ran long ago.
void fillNice(unsigned core, unsigned count, int nice);
void fill(unsigned core, unsigned count);

// core's thread has just gone to sleep, nothing queued: its pull, with its lock held as the scheduler holds it.
bool idleOn(unsigned core);

// The coldest thread core holds now.
struct Thread *heldBy(unsigned core);

// Whether core holds only from's thread index, moved there.
bool pulledFrom(unsigned core, unsigned from, unsigned index);
