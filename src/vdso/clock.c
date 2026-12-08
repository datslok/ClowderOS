// The vDSO's clock functions, Linux's lib/vdso/gettimeofday.c: this file runs in programs, not in the kernel
// (docs/architecture/vdso.md). The clock's page lies just below the library (vdso/vdso.ld). What it cannot answer, a
// CPU-time clock or a clock that is not the TSC, goes to the system call. A bad pointer is the program's own SIGSEGV,
// as with Linux's.
#include "arch/cpu.h"
#include "lib/clock_types.h"
#include "syscall/numbers.h"
#include "time/clock_page.h"

// Hidden, so reached relative to the code: nothing relocates this library.
[[gnu::visibility("hidden")]] extern struct ClockPage vdsoClockPage;

static int64_t systemCall(int64_t number, uint64_t first, const void *second) {
    int64_t result;
    __asm__ volatile("syscall" : "=a"(result) : "a"(number), "D"(first), "S"(second) : "rcx", "r11", "memory");
    return result;
}

static uint64_t sinceBoot(void) {
    return clockRead(&vdsoClockPage.clock, cpuReadTsc());
}

int __vdso_clock_gettime(int32_t clock, struct Timespec *time) {
    bool tellsDate = clockIsIn(clock, DATE_CLOCKS);
    if (!vdsoClockPage.onTsc || (!tellsDate && !clockIsIn(clock, BOOT_CLOCKS))) {
        return (int)systemCall(SYS_clock_gettime, (uint32_t)clock, time);
    }
    uint64_t ns = sinceBoot();
    *time = timespecFrom(tellsDate ? clockPageDate(&vdsoClockPage, ns) : ns);
    return 0;
}

int __vdso_clock_getres(int32_t clock, struct Timespec *resolution) {
    if (!clockIsIn(clock, DATE_CLOCKS | BOOT_CLOCKS)) {
        return (int)systemCall(SYS_clock_getres, (uint32_t)clock, resolution);
    }
    if (resolution != nullptr) {
        *resolution = timespecFrom(CLOCK_RESOLUTION_NS);
    }
    return 0;
}

int __vdso_gettimeofday(struct Timeval *time, struct Timezone *zone) {
    if (!vdsoClockPage.onTsc) {
        return (int)systemCall(SYS_gettimeofday, (uintptr_t)time, zone);
    }
    if (time != nullptr) {
        *time = timevalFrom(clockPageDate(&vdsoClockPage, sinceBoot()));
    }
    if (zone != nullptr) {
        *zone = (struct Timezone){};
    }
    return 0;
}

int64_t __vdso_time(int64_t *time) {
    if (!vdsoClockPage.onTsc) {
        return systemCall(SYS_time, (uintptr_t)time, nullptr);
    }
    int64_t seconds = timespecFrom(clockPageDate(&vdsoClockPage, sinceBoot())).seconds;
    if (time != nullptr) {
        *time = seconds;
    }
    return seconds;
}

// Linux's second names for them, weak.
[[gnu::weak, gnu::alias("__vdso_clock_gettime")]] int clock_gettime(int32_t clock, struct Timespec *time);
[[gnu::weak, gnu::alias("__vdso_clock_getres")]] int clock_getres(int32_t clock, struct Timespec *resolution);
[[gnu::weak, gnu::alias("__vdso_gettimeofday")]] int gettimeofday(struct Timeval *time, struct Timezone *zone);
[[gnu::weak, gnu::alias("__vdso_time")]] int64_t time(int64_t *time);
