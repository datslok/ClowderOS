// What the vDSO's files share. They run in programs, not in the kernel (docs/architecture/vdso.md).
#pragma once

#include "syscall/numbers.h"
#include "time/clock_page.h"

#include <stdint.h>

// The page the kernel keeps, just below the library (vdso/vdso.ld). Hidden, so reached relative to the code: nothing
// relocates this library.
[[gnu::visibility("hidden")]] extern struct ClockPage vdsoClockPage;

static inline int64_t systemCall(int64_t number, uint64_t first, uint64_t second, uint64_t third) {
    int64_t result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"(number), "D"(first), "S"(second), "d"(third)
                     : "rcx", "r11", "memory");
    return result;
}
