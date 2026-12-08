// A static Linux program asking the time by clock_gettime(2), clock_getres(2), gettimeofday(2), time(2) and times(2),
// and what it has used by getrusage(2), built by Clang without a libc (the Makefile's programs;
// tests/programs/start.S): each answer checked against Linux's.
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

// The least time spin takes in user mode, and a block's pages in the kernel, on any machine: far less than either
// takes, far more than the calls around them.
static constexpr int64_t SPIN_LEAST_US = 2'000;
static constexpr int64_t PAGES_LEAST_US = 200;
static constexpr int TRIES = 10;
static constexpr uint64_t MADV_DONTNEED = 4;
static constexpr uint64_t MADV_POPULATE_WRITE = 23;
static constexpr int64_t BLOCK_PAGES = BLOCK / PAGE;
static constexpr int64_t BLOCK_KIB = BLOCK / 1024;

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

// What the process has used; majorFaults -1 when the call fails.
static struct Rusage usageNow(void) {
    struct Rusage usage = {};
    if (linuxCall3(SYS_getrusage, 0, address(&usage), 0) != 0) {
        usage.majorFaults = -1;
    }
    return usage;
}

static int64_t userUs(const struct Rusage *usage) {
    return usage->userSeconds * 1'000'000 + usage->userMicroseconds;
}

static int64_t systemUs(const struct Rusage *usage) {
    return usage->systemSeconds * 1'000'000 + usage->systemMicroseconds;
}

static void spin(uint64_t) {
    for (volatile uint32_t count = 0; count < 20'000'000; count++) {
    }
}

static long mapBlock(uint64_t flags) {
    return linuxCall6(SYS_mmap, 0, BLOCK, PROT_READ_WRITE, MAP_PRIVATE_ANONYMOUS | flags, UINT64_MAX, 0);
}

// One call that zeroes the block's 8 MiB.
static void populate(uint64_t block) {
    linuxCall3(SYS_madvise, block, BLOCK, MADV_POPULATE_WRITE);
}

// 2048 page faults, so into the kernel by exceptions, not calls.
static void touch(uint64_t block) {
    for (uint64_t at = 0; at < BLOCK; at += PAGE) {
        *(volatile uint8_t *)(block + at) = 1;
    }
}

// Whether work, on an empty block, took at least leastUs of the time of tells. Never at most, nor a share of the
// whole: a busy PC stops QEMU anywhere, which only adds time. A few tries, as one such stop while the kernel reads its
// two clocks shifts a little time from one count to the other.
static bool takesAtLeast(int64_t (*of)(const struct Rusage *usage), int64_t leastUs, void (*work)(uint64_t block)) {
    long block = mapBlock(0);
    for (int attempt = 0; block > 0 && attempt < TRIES; attempt++) {
        struct Rusage before = usageNow();
        work((uint64_t)block);
        struct Rusage after = usageNow();
        if (of(&after) - of(&before) >= leastUs) {
            return linuxCall3(SYS_munmap, (uint64_t)block, BLOCK, 0) == 0;
        }
        linuxCall3(SYS_madvise, (uint64_t)block, BLOCK, MADV_DONTNEED);
    }
    return false;
}

// Each clock read no less than the one before: user mode's part, all of it twice.
static bool clocksAgree(void) {
    int64_t user = now(OWN_VIRT);
    int64_t all = now(OWN_SCHED);
    return user > 0 && user <= all && now(OWN_PROF) >= all && now(OWN_VIRT) >= user;
}

// User mode again at the end: an exception's way in not counted breaks the sum only from there on.
static int checkUserTime(void) {
    if (!takesAtLeast(userUs, SPIN_LEAST_US, spin) || !clocksAgree()) {
        return 13;
    }
    if (!takesAtLeast(systemUs, PAGES_LEAST_US, populate)) {
        return 14;
    }
    return !takesAtLeast(systemUs, PAGES_LEAST_US, touch) || !takesAtLeast(userUs, SPIN_LEAST_US, spin) ||
                   !clocksAgree()
               ? 15
               : 0;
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

// Each page of a block of BLOCK_PAGES read, or written too.
static void touchBlock(uint64_t block, bool write) {
    for (uint64_t at = 0; at < BLOCK; at += PAGE) {
        volatile uint8_t *byte = (volatile uint8_t *)(block + at);
        if (write) {
            *byte = 1;
        } else {
            (void)*byte;
        }
    }
}

// A block read is a fault a page but no memory; written, a fault and a page each; dropped and populated again, the
// same peak.
static int checkMemoryUsed(void) {
    long mapped = mapBlock(0);
    if (mapped < 0) {
        return 19;
    }
    // The peak brought up to what is held, as the block above was given back.
    uint64_t block = (uint64_t)mapped;
    if (mapBlock(MAP_POPULATE) < 0) {
        return 19;
    }
    struct Rusage start = usageNow();
    touchBlock(block, false);
    struct Rusage readOnce = usageNow();
    if (readOnce.majorFaults != 0 || readOnce.minorFaults != start.minorFaults + BLOCK_PAGES ||
        readOnce.peakKib != start.peakKib) {
        return 20;
    }
    touchBlock(block, true);
    struct Rusage written = usageNow();
    if (written.minorFaults != readOnce.minorFaults + BLOCK_PAGES || written.peakKib != start.peakKib + BLOCK_KIB) {
        return 21;
    }
    if (linuxCall3(SYS_madvise, block, BLOCK, MADV_DONTNEED) != 0 || usageNow().peakKib != written.peakKib ||
        mapBlock(MAP_POPULATE) < 0) {
        return 22;
    }
    struct Rusage populated = usageNow();
    return populated.peakKib != written.peakKib || populated.minorFaults != written.minorFaults + BLOCK_PAGES ? 23 : 0;
}

// The times against the clocks read around the call.
static int checkUsage(void) {
    int64_t user = now(OWN_VIRT) / 1000;
    struct Rusage usage = usageNow();
    int64_t told = userUs(&usage);
    int64_t system = systemUs(&usage);
    if (told < user || told > now(OWN_VIRT) / 1000 || system <= 0 || told + system > now(OWN_SCHED) / 1000) {
        return 24;
    }
    struct Rusage children = {.peakKib = 1, .minorFaults = 1};
    if (linuxCall3(SYS_getrusage, (uint64_t)-1, address(&children), 0) != 0 || children.peakKib != 0 ||
        children.minorFaults != 0) {
        return 25;
    }
    return linuxCall3(SYS_getrusage, 2, UNMAPPED, 0) != -EINVAL || linuxCall3(SYS_getrusage, 0, UNMAPPED, 0) != -EFAULT
               ? 26
               : 0;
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
    int (*const checks[])(void) = {checkClocks, checkOldCalls,   checkCpuTime, checkUserTime,
                                   checkTimes,  checkMemoryUsed, checkUsage,   checkRefusals};
    for (size_t index = 0; index < sizeof checks / sizeof checks[0]; index++) {
        int failed = checks[index]();
        if (failed != 0) {
            return failed;
        }
    }
    linuxWrite(1, address(PASSED), sizeof PASSED - 1);
    return 0;
}
