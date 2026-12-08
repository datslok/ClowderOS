// A static Linux program asking the time by clock_gettime(2), clock_getres(2), gettimeofday(2), time(2) and times(2),
// built by Clang without a libc (the Makefile's programs; tests/programs/start.S): each answer checked against Linux's.
// The boot test powers the machine on at 2028-02-29T23:30:00, a leap day. The exit code is the number of the first
// check that failed, 0 when all passed.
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

// This process's time in user mode and the kernel, in user mode alone, and as the scheduler counts it.
static constexpr uint64_t OWN_PROF = (uint32_t)-8;
static constexpr uint64_t OWN_VIRT = (uint32_t)-7;
static constexpr uint64_t OWN_SCHED = (uint32_t)-6;
static constexpr uint64_t PAGE = 4096;
static constexpr uint64_t BLOCK = 2048 * PAGE;
static constexpr uint64_t PROT_READ_WRITE = 3;
static constexpr uint64_t MAP_PRIVATE_ANONYMOUS = 0x22;
static constexpr uint64_t MAP_POPULATE = 0x8000;
static constexpr int64_t CLOCK_TICK = SECOND / 100;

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

static void spin(void) {
    for (volatile uint32_t count = 0; count < 20'000'000; count++) {
    }
}

static long mapBlock(uint64_t flags) {
    return linuxCall6(SYS_mmap, 0, BLOCK, PROT_READ_WRITE, MAP_PRIVATE_ANONYMOUS | flags, UINT64_MAX, 0);
}

// One call that zeroes 8 MiB.
static void populate(void) {
    mapBlock(MAP_POPULATE);
}

// 2048 page faults, so into the kernel by exceptions, not calls.
static void touch(void) {
    volatile uint8_t *block = (volatile uint8_t *)mapBlock(0);
    for (uint64_t at = 0; at < BLOCK; at += PAGE) {
        block[at] = 1;
    }
}

// Whether most of the time work took was in user mode: 1 or 0, or -1 for clocks that disagree.
static int mostlyUser(void (*work)(void)) {
    int64_t user = now(OWN_VIRT);
    int64_t all = now(OWN_SCHED);
    work();
    int64_t userAfter = now(OWN_VIRT);
    int64_t allAfter = now(OWN_SCHED);
    if (user <= 0 || user > all || userAfter < user || userAfter > allAfter || now(OWN_PROF) < allAfter) {
        return -1;
    }
    return (userAfter - user) * 2 > allAfter - all;
}

// User mode again at the end: an exception's way in not counted breaks the sum only from there on.
static int checkUserTime(void) {
    if (mostlyUser(spin) != 1) {
        return 13;
    }
    if (mostlyUser(populate) != 0) {
        return 14;
    }
    return mostlyUser(touch) != 0 || mostlyUser(spin) != 1 ? 15 : 0;
}

// struct tms against the clocks read around it.
static int checkTimes(void) {
    int64_t tms[4] = {-1, -1, -1, -1};
    int64_t user = now(OWN_VIRT) / CLOCK_TICK;
    int64_t boot = now(1) / CLOCK_TICK;
    long answer = linuxCall3(SYS_times, address(tms), 0, 0);
    if (answer < boot || answer > now(1) / CLOCK_TICK || linuxCall3(SYS_times, 0, 0, 0) < answer) {
        return 16;
    }
    if (tms[0] < user || tms[0] > now(OWN_VIRT) / CLOCK_TICK || tms[1] < 0 ||
        tms[0] + tms[1] > now(OWN_SCHED) / CLOCK_TICK || tms[2] != 0 || tms[3] != 0) {
        return 17;
    }
    return linuxCall3(SYS_times, UNMAPPED, 0, 0) != -EFAULT ? 18 : 0;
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
    int (*const checks[])(void) = {checkClocks, checkOldCalls, checkCpuTime, checkUserTime, checkTimes, checkRefusals};
    for (size_t index = 0; index < sizeof checks / sizeof checks[0]; index++) {
        int failed = checks[index]();
        if (failed != 0) {
            return failed;
        }
    }
    linuxWrite(1, address(PASSED), sizeof PASSED - 1);
    return 0;
}
