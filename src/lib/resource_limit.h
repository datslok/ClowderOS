// What a process may use, by Linux's numbers (include/uapi/asm-generic/resource.h): kept by proc/limits.h, enforced by
// the system each one limits.
#pragma once

#include <stdint.h>

enum LimitedResource : unsigned {
    RLIMIT_CPU = 0,
    RLIMIT_FSIZE = 1,
    RLIMIT_DATA = 2,
    RLIMIT_STACK = 3,
    RLIMIT_CORE = 4,
    RLIMIT_RSS = 5,
    RLIMIT_NPROC = 6,
    RLIMIT_NOFILE = 7,
    RLIMIT_MEMLOCK = 8,
    RLIMIT_AS = 9,
    RLIMIT_LOCKS = 10,
    RLIMIT_SIGPENDING = 11,
    RLIMIT_MSGQUEUE = 12,
    RLIMIT_NICE = 13,
    RLIMIT_RTPRIO = 14,
    RLIMIT_RTTIME = 15,
    RLIM_NLIMITS = 16,
};

static constexpr uint64_t RLIM_INFINITY = UINT64_MAX;

// Linux's _STK_LIM: RLIMIT_STACK's default soft limit, 8 MiB.
static constexpr uint64_t STACK_LIMIT_DEFAULT = 8 * 1024 * 1024;

// Linux's struct rlimit64, as programs pass it: the limit enforced, and the most a program may raise it to.
struct ResourceLimit {
    uint64_t soft;
    uint64_t hard;
};
