// The calls that tell the time, Linux master's (Dec 2026) kernel/time/posix-timers.c, posix-cpu-timers.c and time.c:
// clock_gettime(2), clock_getres(2), gettimeofday(2), time(2).
#pragma once

#include "lib/clock_types.h"

#include <stdint.h>

// A negative ID (include/linux/posix-timers_types.h): the bits above the low three are the process's or thread's ID
// inverted, 0 for the caller's; bit 2 is set for a thread; the low two say which time: user mode and the kernel, user
// mode alone, or the scheduler's count, which for us is the first one too.
static constexpr int32_t CPUCLOCK_PERTHREAD_MASK = 4;
static constexpr int32_t CPUCLOCK_CLOCK_MASK = 3;
static constexpr int32_t CPUCLOCK_PROF = 0;
static constexpr int32_t CPUCLOCK_VIRT = 1;
static constexpr int32_t CPUCLOCK_SCHED = 2;
static constexpr int32_t CPUCLOCK_MAX = 3;
