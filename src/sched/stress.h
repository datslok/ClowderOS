// A stress test of sleeping and waking, Linux's hackbench (perf bench sched messaging, tools/perf/bench/
// sched-messaging.c): groups of senders and receivers, each sender passing its messages to every receiver of its group
// through the receiver's mailbox, a pipe of STRESS_MAILBOX_SLOTS messages woken as Linux's pipes are (fs/pipe.c): a
// sender sleeps while the box is full, the receiver while it is empty, so threads sleep and wake each other on every
// core. Each receiver checks each sender's messages come once and in order. Pure and in the kernel's tree, as Linux's
// rcutorture and locktorture: the caller makes and queues the threads, waits for stressDone, then reads the result.
// Cost: only when run, a test's.
#pragma once

#include "arch/spinlock.h"
#include "sched/wait.h"

#include <stdint.h>

static constexpr unsigned STRESS_GROUPS_MAX = 4;
// Senders a group, and as many receivers (hackbench's num_fds, 20 by default).
static constexpr unsigned STRESS_PAIRS_MAX = 8;
static constexpr unsigned STRESS_MAILBOX_SLOTS = 4;
static constexpr unsigned STRESS_WORKERS_MAX = STRESS_GROUPS_MAX * STRESS_PAIRS_MAX * 2;

// A receiver's pipe: senders wait for room, exclusively, as Linux's pipe_write on wr_wait; the receiver for data.
struct StressMailbox {
    struct SpinLock lock;
    struct WaitQueue room;
    struct WaitQueue data;
    uint64_t slots[STRESS_MAILBOX_SLOTS];
    unsigned head;
    unsigned count;
};

// What a receiver took: how many, the next sequence wanted from each sender, and whether one came out of order.
struct StressReceived {
    unsigned count;
    unsigned next[STRESS_PAIRS_MAX];
    bool outOfOrder;
};

struct Stress;

// The argument of each worker's thread.
struct StressWorker {
    struct Stress *stress;
    unsigned group;
    unsigned index;
    bool sender;
};

struct Stress {
    unsigned groups;
    unsigned pairs;
    // Each sender's messages to each receiver (hackbench's loops, 100 by default).
    unsigned messages;
    struct StressMailbox mailboxes[STRESS_GROUPS_MAX][STRESS_PAIRS_MAX];
    struct StressReceived received[STRESS_GROUPS_MAX][STRESS_PAIRS_MAX];
    struct StressWorker workers[STRESS_WORKERS_MAX];
    // Workers ended, and the cores (by run queue number, up to 64) any ran on: atomic.
    unsigned done;
    uint64_t cores;
    // Woken as each worker ends, for a caller sleeping until stressDone, as hackbench's parent waits for its children.
    struct WaitQueue ended;
};

// A message: its sender's index within the group and its sequence, from 0.
static inline uint64_t stressMessage(unsigned sender, unsigned sequence) {
    return (uint64_t)sender << 32 | sequence;
}

// stress ready for groups x pairs senders and as many receivers (capped at the maxima), each sender's messages to
// each receiver; its workers are stress->workers[0 .. stressWorkerCount).
void stressInit(struct Stress *stress, unsigned groups, unsigned pairs, unsigned messages);
unsigned stressWorkerCount(const struct Stress *stress);

// A worker's thread function, its argument a struct StressWorker.
void stressWork(void *argument);

// Whether every worker has ended.
bool stressDone(const struct Stress *stress);

// Receivers that did not get each sender's messages exactly once and in order: 0 when all did.
unsigned stressWrong(const struct Stress *stress);
