// What a process has used, Linux master's (Dec 2026) kernel/sys.c: times(2).
#pragma once

#include "lib/time_units.h"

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
