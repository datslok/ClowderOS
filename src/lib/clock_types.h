// What programs ask the time with: Linux's clock IDs and structs, shared by the system calls (syscall/clock.c) and the
// library the kernel maps into every program (vdso/clock.c), so both answer alike.
#pragma once

#include "lib/time_units.h"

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

// The clocks telling the date, and those counting from the boot, a bit each. Coarse clocks are exact: Linux's are the
// last tick's time, and there is no tick. Nothing slews the clock and nothing suspends the machine yet, so the raw
// clock and the one counting suspends are the monotonic one; atomic time (TAI) is UTC until someone sets its offset, as
// Linux starts.
static constexpr uint32_t DATE_CLOCKS = 1u << CLOCK_REALTIME | 1u << CLOCK_REALTIME_COARSE | 1u << CLOCK_TAI;
static constexpr uint32_t BOOT_CLOCKS =
    1u << CLOCK_MONOTONIC | 1u << CLOCK_MONOTONIC_RAW | 1u << CLOCK_MONOTONIC_COARSE | 1u << CLOCK_BOOTTIME;

static inline bool clockIsIn(int32_t clock, uint32_t clocks) {
    return (uint32_t)clock < 32 && (1u << clock & clocks) != 0;
}

// Every clock's resolution: 1 ns, as Linux's with high-resolution timers. Linux's coarse ones say a tick (1 to 10 ms);
// ours are as fine as the rest, and Wine takes them only when they are 1 ms or finer.
static constexpr uint64_t CLOCK_RESOLUTION_NS = 1;

// struct __kernel_timespec and struct __kernel_old_timeval.
struct Timespec {
    int64_t seconds;
    int64_t nanoseconds;
};
struct Timeval {
    int64_t seconds;
    int64_t microseconds;
};
// struct timezone. The kernel's is 0, as Linux's until settimeofday(2).
struct Timezone {
    int32_t minutesWest;
    int32_t dstTime;
};

static inline struct Timespec timespecFrom(uint64_t ns) {
    return (struct Timespec){
        .seconds = (int64_t)(ns / NS_PER_SECOND),
        .nanoseconds = (int64_t)(ns % NS_PER_SECOND),
    };
}

static inline struct Timeval timevalFrom(uint64_t ns) {
    return (struct Timeval){
        .seconds = (int64_t)(ns / NS_PER_SECOND),
        .microseconds = (int64_t)(ns % NS_PER_SECOND / NS_PER_US),
    };
}
