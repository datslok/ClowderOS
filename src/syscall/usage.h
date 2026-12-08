// What a process has used, Linux master's (Dec 2026) kernel/sys.c: getrusage(2), times(2).
#pragma once

#include "lib/clock_types.h"

#include <stdint.h>

// Linux's USER_HZ, what sysconf(_SC_CLK_TCK) says: 100 a second, whatever the kernel's own tick.
static constexpr uint64_t NS_PER_CLOCK_TICK = NS_PER_SECOND / 100;

// struct tms, in clock ticks.
struct Tms {
    int64_t user;
    int64_t system;
    int64_t childrenUser;
    int64_t childrenSystem;
};

// Whom getrusage(2) is asked about (include/uapi/linux/resource.h).
enum RusageWho : int32_t {
    RUSAGE_CHILDREN = -1,
    RUSAGE_SELF = 0,
    RUSAGE_THREAD = 1,
};

// struct rusage. Those Linux never fills are named as there.
struct Rusage {
    struct Timeval user;
    struct Timeval system;
    // In KiB.
    int64_t peakMemory;
    int64_t ixrss;
    int64_t idrss;
    int64_t isrss;
    int64_t minorFaults;
    int64_t majorFaults;
    int64_t nswap;
    int64_t blocksIn;
    int64_t blocksOut;
    int64_t msgsnd;
    int64_t msgrcv;
    int64_t nsignals;
    int64_t voluntarySwitches;
    int64_t involuntarySwitches;
};
