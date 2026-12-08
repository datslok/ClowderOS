// The calls that tell the time, Linux master's (Dec 2026) kernel/time/posix-timers.c, posix-cpu-timers.c and time.c:
// clock_gettime(2), clock_getres(2), gettimeofday(2), time(2).
#pragma once

#include <stdint.h>

// Linux's clock IDs (include/uapi/linux/time.h). A negative one names a process's or a thread's CPU time, or an open
// device.
enum ClockId : int32_t {
    CLOCK_REALTIME = 0,
    CLOCK_MONOTONIC = 1,
    CLOCK_PROCESS_CPUTIME_ID = 2,
    CLOCK_THREAD_CPUTIME_ID = 3,
    CLOCK_MONOTONIC_RAW = 4,
    CLOCK_REALTIME_COARSE = 5,
    CLOCK_MONOTONIC_COARSE = 6,
    CLOCK_BOOTTIME = 7,
    CLOCK_TAI = 11,
};

// A negative ID (include/linux/posix-timers_types.h): the bits above the low three are the process's or thread's ID
// inverted, 0 for the caller's; bit 2 is set for a thread; the low two say which time.
static constexpr int32_t CPUCLOCK_PERTHREAD_MASK = 4;
static constexpr int32_t CPUCLOCK_CLOCK_MASK = 3;
static constexpr int32_t CPUCLOCK_SCHED = 2;

// struct __kernel_timespec and struct __kernel_old_timeval.
struct Timespec {
    int64_t seconds;
    int64_t nanoseconds;
};
struct Timeval {
    int64_t seconds;
    int64_t microseconds;
};
// struct timezone.
struct Timezone {
    int32_t minutesWest;
    int32_t dstTime;
};
