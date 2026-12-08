// The boot's thread tests, each asked for on the command line (docs/architecture/boot-tests.md), run by the boot core
// as its idle thread.
#pragma once

#include "mm/address_space.h"

// test-threads: three threads take three turns each, in order, exit and are freed; three more take two stacks from
// the cache. A panic on anything else.
void threadTestTurns(void);

// test-thread-panic: a thread panics, its call trace ending at the thread's first code.
void threadTestPanic(void);

// test-thread-overflow: a thread recurses into its stack's guard page, a #DF the IST's stack must catch.
void threadTestOverflow(void);

// test-preempt: two threads that never yield take turns by the slice's timer alone, none while the other holds a
// spinlock; the timer disarmed once they exit. A panic on anything else.
void threadTestPreempt(void);

// test-spaces, on 2 CPUs: a page of one space replaced while CPU 1 runs another is read anew on its return; threads in
// two address spaces run on CPU 1 in each one's tables (CR3), a kernel thread after each in the one loaded; the first
// space freed once CPU 1 loaded the second, the second kept by CPU 1. A panic on anything else.
void threadTestSpaces(const struct AddressSpaceMemory *memory);

// test-wake, on 4 CPUs: threads on CPUs 1 and 2 ping-pong 10000 times on wait queues, every wake across cores; a
// thread with a short slice, woken from CPU 0, preempts CPU 3's long-sliced spinner within 50 ms, by the kick alone;
// each core's wakes logged. A panic on anything else.
void threadTestWake(void);

// test-balance, on 4 CPUs: four spinning threads made on CPU 0, the other CPUs idle, end on four CPUs within 100 ms:
// only CPU 0's kicks to an idle core move them (sched/nohz.h), as no core goes idle meanwhile to pull. A panic on
// anything else.
void threadTestBalance(void);

// test-wake-stress, on 4 CPUs: Linux's hackbench (sched/stress.h), 64 threads made on CPU 0 passing 51200 messages
// through mailboxes, sleeping and waking each other; every message once and in order, the threads on every CPU,
// each dead and let go by its reference once all ended, within 20 s; each core's wakes logged. A panic on anything
// else.
void threadTestWakeStress(void);
