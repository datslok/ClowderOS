// The test build's stand-in for the kernel's src/arch/preempt_count.h: Windows keeps its own thread data in GS, so
// each thread (a core in the tests) keeps its preemption count in a thread_local. Found first, as
// tests/fake/arch/interrupt_flag.h is.
#pragma once

#include <stdint.h>

// PREEMPT_ENABLED in every thread, as on a core; tests/fake_preempt.c. Reached afresh at each use, as the fake
// interrupt flag (tests/fake/arch/interrupt_flag.h says why): a thread moved between cores must count on its new one.
[[gnu::noinline]] uint64_t *fakePreemptCountHere(void);
#define fakePreemptCount (*fakePreemptCountHere())

static inline uint64_t preemptCountRead(void) {
    return fakePreemptCount;
}

static inline void preemptCountAdd(uint64_t value) {
    fakePreemptCount += value;
}

static inline void preemptCountAnd(uint64_t mask) {
    fakePreemptCount &= mask;
}

static inline void preemptCountOr(uint64_t bits) {
    fakePreemptCount |= bits;
}

static inline bool preemptCountDecrementToZero(void) {
    return --fakePreemptCount == 0;
}
