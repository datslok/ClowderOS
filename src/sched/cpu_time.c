#include "sched/cpu_time.h"

uint64_t userCyclesAt(const struct UserCycles *cycles, uint64_t tsc) {
    int64_t balance = __atomic_load_n(&cycles->balance, __ATOMIC_RELAXED);
    if (balance >= 0) {
        return (uint64_t)balance;
    }
    // Below 0 still: the thread left the kernel after tsc was read.
    int64_t sum = balance + (int64_t)tsc;
    return sum > 0 ? (uint64_t)sum : 0;
}

void cpuTimeSplit(struct CpuTime *told, uint64_t runtimeNs, uint64_t userNs) {
    if (told->userNs + told->systemNs >= runtimeNs) {
        return;
    }
    uint64_t most = runtimeNs - told->systemNs;
    uint64_t user = userNs < most ? userNs : most;
    if (user < told->userNs) {
        user = told->userNs;
    }
    *told = (struct CpuTime){.userNs = user, .systemNs = runtimeNs - user};
}
