// The boot's thread tests, each asked for on the command line (docs/architecture/boot-tests.md), run by the boot core
// as its idle thread.
#pragma once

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
