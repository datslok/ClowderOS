// A static Linux program asking the time by clock_gettime(2), clock_getres(2), gettimeofday(2) and time(2), built by
// Clang without a libc (the Makefile's programs; tests/programs/start.S): each answer checked against Linux's. The boot
// test powers the machine on at 2028-02-29T23:30:00, a leap day. The exit code is the number of the first check that
// failed, 0 when all passed.
#include "syscalls.h"

#include <stddef.h>
#include <stdint.h>

static constexpr long EFAULT = 14;
static constexpr long EINVAL = 22;

static constexpr uint64_t UNMAPPED = 0x10000;
// 2028-02-29T23:30:00 UTC, and how long a slow boot may take to get here.
static constexpr int64_t POWER_ON = 1'835'479'800;
static constexpr int64_t BOOT_MOST = 600;
static constexpr int64_t SECOND = 1'000'000'000;
static constexpr uint64_t PROCESS_CPU = 2;
static constexpr uint64_t THREAD_CPU = 3;

struct Time {
    int64_t seconds;
    int64_t parts;
};

static const char PASSED[] = "clock_check: the date, the clocks and the CPU time as Linux's\n";

static uint64_t address(const void *data) {
    return (uint64_t)(uintptr_t)data;
}

// A clock in nanoseconds, or a negated error code.
static int64_t now(uint64_t clock) {
    struct Time time = {.seconds = -1, .parts = -1};
    long error = linuxCall3(SYS_clock_gettime, clock, address(&time), 0);
    if (error != 0) {
        return error;
    }
    return time.parts < 0 || time.parts >= SECOND ? -1 : time.seconds * SECOND + time.parts;
}

static bool dateRight(int64_t seconds) {
    return seconds >= POWER_ON && seconds < POWER_ON + BOOT_MOST;
}

// The date's clocks, then those since the boot, each read in turn: none behind the one before.
static int checkClocks(void) {
    static const uint8_t DATES[] = {0, 5, 11, 0};
    static const uint8_t SINCE_BOOT[] = {1, 4, 6, 7, 1};
    int64_t last = 0;
    for (size_t index = 0; index < sizeof DATES; index++) {
        int64_t time = now(DATES[index]);
        if (time < last || !dateRight(time / SECOND)) {
            return 1;
        }
        last = time;
    }
    last = 1;
    for (size_t index = 0; index < sizeof SINCE_BOOT; index++) {
        int64_t time = now(SINCE_BOOT[index]);
        if (time < last || time > BOOT_MOST * SECOND) {
            return 2;
        }
        last = time;
    }
    return 0;
}

static int checkOldCalls(void) {
    struct Time time = {};
    int32_t zone[2] = {-1, -1};
    int64_t seconds = 0;
    if (linuxCall3(SYS_gettimeofday, address(&time), address(zone), 0) != 0 || !dateRight(time.seconds) ||
        time.parts < 0 || time.parts >= 1'000'000 || zone[0] != 0 || zone[1] != 0) {
        return 3;
    }
    long answer = linuxCall3(SYS_time, address(&seconds), 0, 0);
    if (answer != seconds || answer < time.seconds || !dateRight(answer) || !dateRight(linuxCall3(SYS_time, 0, 0, 0))) {
        return 4;
    }
    return linuxCall3(SYS_gettimeofday, 0, 0, 0) != 0 ? 5 : 0;
}

// Spun for 5 ms of its own CPU time: that clock moves, and no faster than the one since the boot.
static int checkCpuTime(void) {
    int64_t wall = now(1);
    int64_t start = now(THREAD_CPU);
    int64_t spent = 0;
    while (start >= 0 && spent < 5'000'000) {
        spent = now(THREAD_CPU) - start;
        if (now(1) - wall > 30 * SECOND) {
            return 6;
        }
    }
    if (start < 0 || spent > now(1) - wall) {
        return 7;
    }
    // Its process's by the plain clock, by ID 0, and by its own ID; its thread's by ID. One thread, so one time.
    uint64_t id = (uint64_t)linuxCall3(SYS_gettid, 0, 0, 0);
    const uint64_t clocks[] = {PROCESS_CPU, (uint32_t)-6, (~id << 3 | 2) & UINT32_MAX, (~id << 3 | 6) & UINT32_MAX};
    int64_t last = start + spent;
    for (size_t index = 0; index < sizeof clocks / sizeof clocks[0]; index++) {
        int64_t time = now(clocks[index]);
        if (time < last) {
            return 8;
        }
        last = time;
    }
    return now((~(id + 1000) << 3 | 2) & UINT32_MAX) != -EINVAL ? 9 : 0;
}

static int checkRefusals(void) {
    struct Time time = {};
    if (now(8) != -EINVAL || now(10) != -EINVAL || now(16) != -EINVAL || now(1000) != -EINVAL) {
        return 10;
    }
    if (linuxCall3(SYS_clock_gettime, 1, UNMAPPED, 0) != -EFAULT || linuxCall3(SYS_clock_gettime, 1, 0, 0) != -EFAULT ||
        linuxCall3(SYS_clock_gettime, 10, UNMAPPED, 0) != -EINVAL || linuxCall3(SYS_time, UNMAPPED, 0, 0) != -EFAULT ||
        linuxCall3(SYS_gettimeofday, UNMAPPED, 0, 0) != -EFAULT ||
        linuxCall3(SYS_gettimeofday, 0, UNMAPPED, 0) != -EFAULT) {
        return 11;
    }
    if (linuxCall3(SYS_clock_getres, 1, address(&time), 0) != 0 || time.seconds != 0 || time.parts != 1 ||
        linuxCall3(SYS_clock_getres, 1, 0, 0) != 0 || linuxCall3(SYS_clock_getres, 10, 0, 0) != -EINVAL ||
        linuxCall3(SYS_clock_getres, 1, UNMAPPED, 0) != -EFAULT) {
        return 12;
    }
    return 0;
}

int programCheck(uint64_t *stack, uint64_t registers, uint64_t flags) {
    (void)stack;
    (void)registers;
    (void)flags;
    int (*const checks[])(void) = {checkClocks, checkOldCalls, checkCpuTime, checkRefusals};
    for (size_t index = 0; index < sizeof checks / sizeof checks[0]; index++) {
        int failed = checks[index]();
        if (failed != 0) {
            return failed;
        }
    }
    linuxWrite(1, address(PASSED), sizeof PASSED - 1);
    return 0;
}
