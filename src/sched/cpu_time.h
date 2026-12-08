// A thread's time in user mode and in the kernel, Linux's utime and stime. There is no tick to sample them by, so the
// time in user mode is measured: the TSC read at every way into the kernel and every way out. A thread changes cores
// only in the kernel, so each stretch begins and ends on one core's TSC, and a switch has nothing to count. The time in
// the kernel is the rest of what the scheduler counted. Pure: the TSC is the caller's.
#pragma once

#include <stdint.h>

struct CpuTime {
    uint64_t userNs;
    uint64_t systemNs;
};

// The TSC cycles a thread spent in user mode, in one word, so another core never reads half of a change: the sum while
// it is in the kernel; in user mode the sum less the TSC it left the kernel at, below 0, as no thread has run for
// longer than the TSC has counted. Written by the thread's own core alone, interrupts off: plain moves on x86.
struct UserCycles {
    int64_t balance;
};

static inline void userCyclesLeaveKernel(struct UserCycles *cycles, uint64_t tsc) {
    __atomic_store_n(&cycles->balance, cycles->balance - (int64_t)tsc, __ATOMIC_RELAXED);
}

static inline void userCyclesEnterKernel(struct UserCycles *cycles, uint64_t tsc) {
    __atomic_store_n(&cycles->balance, cycles->balance + (int64_t)tsc, __ATOMIC_RELAXED);
}

// The sum up to now, from any core, tsc read by it before the call. Where the cores' TSCs disagree a thread in user
// mode elsewhere is read wrong, which cpuTimeSplit keeps within bounds; its own count stays right.
uint64_t userCyclesAt(const struct UserCycles *cycles, uint64_t tsc);

// Linux's cputime_adjust: runtimeNs split into userNs, as measured, and the rest, told being the last answer. The two
// always add up to the runtime and neither goes back, though userNs may come from a rate since refined.
void cpuTimeSplit(struct CpuTime *told, uint64_t runtimeNs, uint64_t userNs);
