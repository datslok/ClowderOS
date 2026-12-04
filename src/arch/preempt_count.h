// The preemption count's word on this core and the instructions on it (arch/preempt.h): each one instruction,
// %gs-relative, so an interrupt on the same core never finds it half changed, as Linux's __preempt_count operations.
// Written in assembly: Clang drops the segment from a __seg_gs operand in inline assembly. Its own header so the
// Windows tests, whose GS holds Windows' own thread data, put a thread_local in its place
// (tests/fake/arch/preempt_count.h).
#pragma once

#include "arch/per_core.h"

#include <stdint.h>

// Starts as PREEMPT_ENABLED (arch/per_core.c): nothing holding preemption off, no reschedule wanted.
PER_CORE extern uint64_t preemptCount;

static inline uint64_t preemptCountRead(void) {
    uint64_t value;
    __asm__ volatile("movq %%gs:%1, %0" : "=r"(value) : "m"(preemptCount) : "memory");
    return value;
}

static inline void preemptCountAdd(uint64_t value) {
    __asm__ volatile("addq %1, %%gs:%0" : "+m"(preemptCount) : "er"(value) : "memory");
}

static inline void preemptCountAnd(uint64_t mask) {
    __asm__ volatile("andq %1, %%gs:%0" : "+m"(preemptCount) : "er"(mask) : "memory");
}

static inline void preemptCountOr(uint64_t bits) {
    __asm__ volatile("orq %1, %%gs:%0" : "+m"(preemptCount) : "er"(bits) : "memory");
}

// Linux's __preempt_count_dec_and_test: one decq, its zero flag the answer.
static inline bool preemptCountDecrementToZero(void) {
    bool zero;
    __asm__ volatile("decq %%gs:%0" : "+m"(preemptCount), "=@ccz"(zero) : : "memory");
    return zero;
}
