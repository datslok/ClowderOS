// clock_gettime(2), clock_getres(2), gettimeofday(2) and time(2) (syscall/clock.h), against Linux master's (Dec 2026)
// kernel/time/posix-timers.c, posix-cpu-timers.c and time.c; and the CPU time they read (threadRuntime). The tests'
// kernel clock was never started, so it reads 0 and the date is what realTimeSet gave. Missing pages and moving clocks
// are the boot test's (tests/programs/clock_check.c).
#include "fake_core.h"
#include "find_thread_helpers.h"
#include "lib/errno.h"
#include "proc/process.h"
#include "syscall/clock.h"
#include "syscall/handlers.h"
#include "test.h"
#include "time/kernel_real_time.h"

static constexpr uint64_t KERNEL_ADDRESS = 0xffff800000000000;
static constexpr uint64_t START_NS = 1'000'000'000;
static constexpr uint64_t MS = 1'000'000;
static constexpr uint32_t OWN_ID = 60;
static constexpr uint32_t OTHER_ID = 70;

static struct FakeCore core;
static struct Process process;
static struct Process otherProcess;
static struct Thread other;

static uint64_t address(const void *data) {
    return (uint64_t)(uintptr_t)data;
}

// This thread and another, each a process; the date 2026-12-08T21:59:59.123456789.
static void setUp(void) {
    fakeCoreStart(&core, 2'100'000, START_NS);
    currentThread()->id = OWN_ID;
    processStart(&process, currentThread());
    other = (struct Thread){.id = OTHER_ID, .queue = &core.queue, .fair.sumExecRuntime = 3'000'000'007};
    refcountInit(&other.references, 1);
    processStart(&otherProcess, &other);
    findableThread = &other;
    realTimeSet(1'796'767'199'123'456'789);
}

static struct Timespec told;

static int64_t getTime(int64_t clock) {
    told = (struct Timespec){.seconds = -1, .nanoseconds = -1};
    struct InterruptFrame frame = {.rdi = (uint64_t)clock, .rsi = address(&told)};
    return sysClockGettime(&frame);
}

static int64_t getResolution(int64_t clock) {
    told = (struct Timespec){.seconds = -1, .nanoseconds = -1};
    struct InterruptFrame frame = {.rdi = (uint64_t)clock, .rsi = address(&told)};
    return sysClockGetres(&frame);
}

static void checkTold(int64_t seconds, int64_t nanoseconds) {
    CHECK_EQUAL(told.seconds, seconds);
    CHECK_EQUAL(told.nanoseconds, nanoseconds);
}

// MAKE_PROCESS_CPUCLOCK and MAKE_THREAD_CPUCLOCK.
static int64_t processClock(uint32_t id, int32_t which) {
    return (int32_t)(~id << 3) | which;
}

static int64_t threadClock(uint32_t id, int32_t which) {
    return processClock(id, which) | CPUCLOCK_PERTHREAD_MASK;
}

TEST(clockCallsHaveLinuxsNumbers) {
    CHECK_EQUAL(syscallHandlers[96], sysGettimeofday);
    CHECK_EQUAL(syscallHandlers[201], sysTime);
    CHECK_EQUAL(syscallHandlers[228], sysClockGettime);
    CHECK_EQUAL(syscallHandlers[229], sysClockGetres);
}

// The ID is an int: the register's upper half is ignored.
TEST(clockGettimeTellsTheDateAndTheTimeSinceBoot) {
    setUp();
    static const int64_t DATES[] = {0, 5, 11, 0x100000000};
    for (size_t index = 0; index < sizeof DATES / sizeof DATES[0]; index++) {
        CHECK_EQUAL(getTime(DATES[index]), 0);
        checkTold(1'796'767'199, 123'456'789);
    }
    static const int64_t SINCE_BOOT[] = {1, 4, 6, 7};
    for (size_t index = 0; index < sizeof SINCE_BOOT / sizeof SINCE_BOOT[0]; index++) {
        CHECK_EQUAL(getTime(SINCE_BOOT[index]), 0);
        checkTold(0, 0);
    }
}

TEST(clocksLinuxLacksAreRefusedBeforeTheAddress) {
    setUp();
    static const int64_t CLOCKS[] = {8, 9, 10, 12, 16, 23, 24, INT32_MAX};
    for (size_t index = 0; index < sizeof CLOCKS / sizeof CLOCKS[0]; index++) {
        CHECK_EQUAL(getTime(CLOCKS[index]), (int64_t)-EINVAL);
        CHECK_EQUAL(getResolution(CLOCKS[index]), (int64_t)-EINVAL);
        checkTold(-1, -1);
    }
    struct InterruptFrame frame = {.rdi = 10, .rsi = KERNEL_ADDRESS};
    CHECK_EQUAL(sysClockGettime(&frame), (int64_t)-EINVAL);
    frame.rdi = 1;
    CHECK_EQUAL(sysClockGettime(&frame), (int64_t)-EFAULT);
    CHECK_EQUAL(sysClockGetres(&frame), (int64_t)-EFAULT);
}

// No address is a fault for the time, and nothing for the resolution.
TEST(clockGetresIsANanosecondForEveryClock) {
    setUp();
    static const int64_t CLOCKS[] = {0, 1, 2, 3, 4, 5, 6, 7, 11, -6, -2};
    for (size_t index = 0; index < sizeof CLOCKS / sizeof CLOCKS[0]; index++) {
        CHECK_EQUAL(getResolution(CLOCKS[index]), 0);
        checkTold(0, 1);
    }
    struct InterruptFrame frame = {.rdi = 1};
    CHECK_EQUAL(sysClockGetres(&frame), 0);
}

// -6 and -2 are PROCESS_CLOCK and THREAD_CLOCK. Another process by its ID; another's thread never; a thread that is
// not its process's first is no process, but its own ID will do for its process's time, not for the resolution.
TEST(cpuClocksAreFoundAsLinuxsPidForClock) {
    setUp();
    currentThread()->fair.sumExecRuntime = 2'000'000'005;
    static const int64_t OWN[] = {2, 3, -6, -2};
    for (size_t index = 0; index < sizeof OWN / sizeof OWN[0]; index++) {
        CHECK_EQUAL(getTime(OWN[index]), 0);
        checkTold(2, 5);
    }
    CHECK_EQUAL(getTime(processClock(OTHER_ID, CPUCLOCK_SCHED)), 0);
    checkTold(3, 7);
    CHECK_EQUAL(getResolution(processClock(OTHER_ID, CPUCLOCK_SCHED)), 0);
    CHECK_EQUAL(getTime(threadClock(OTHER_ID, CPUCLOCK_SCHED)), (int64_t)-EINVAL);
    CHECK_EQUAL(getTime(processClock(OTHER_ID + 1, CPUCLOCK_SCHED)), (int64_t)-EINVAL);
    other.process = &process;
    CHECK_EQUAL(getTime(threadClock(OTHER_ID, CPUCLOCK_SCHED)), 0);
    checkTold(3, 7);
    CHECK_EQUAL(getTime(processClock(OTHER_ID, CPUCLOCK_SCHED)), (int64_t)-EINVAL);
    findableThread = currentThread();
    process.id = OTHER_ID;
    CHECK_EQUAL(getTime(processClock(OWN_ID, CPUCLOCK_SCHED)), 0);
    CHECK_EQUAL(getResolution(processClock(OWN_ID, CPUCLOCK_SCHED)), (int64_t)-EINVAL);
    CHECK_EQUAL(other.references.refs, 1);
}

// CPUCLOCK_PROF, VIRT and SCHED: all its time, user mode's, all again; 3 is a device's clock. The fake core's TSC
// counts 2 cycles a nanosecond.
TEST(cpuClocksTellUserModeApart) {
    setUp();
    other.userCycles.balance = 2 * 1'000'000'009;
    currentThread()->fair.sumExecRuntime = 2'000'000'005;
    currentThread()->userCycles.balance = 2 * 1'000'000'003;
    for (int32_t which = 0; which < 3; which++) {
        bool user = which == 1;
        CHECK_EQUAL(getTime(processClock(OTHER_ID, which)), 0);
        checkTold(user ? 1 : 3, user ? 9 : 7);
        CHECK_EQUAL(getTime(threadClock(0, which)), 0);
        checkTold(user ? 1 : 2, user ? 3 : 5);
        CHECK_EQUAL(getResolution(processClock(0, which)), 0);
        checkTold(0, 1);
    }
    CHECK_EQUAL(getTime(processClock(OTHER_ID, 3)), (int64_t)-EINVAL);
    CHECK_EQUAL(getTime(threadClock(0, 3)), (int64_t)-EINVAL);
}

TEST(gettimeofdayAndTimeTellTheDate) {
    setUp();
    struct Timeval time = {};
    struct Timezone zone = {.minutesWest = -1, .dstTime = -1};
    struct InterruptFrame frame = {.rdi = address(&time), .rsi = address(&zone)};
    CHECK_EQUAL(sysGettimeofday(&frame), 0);
    CHECK_EQUAL(time.seconds, 1'796'767'199);
    CHECK_EQUAL(time.microseconds, 123'456);
    CHECK_EQUAL(zone.minutesWest, 0);
    CHECK_EQUAL(zone.dstTime, 0);
    frame = (struct InterruptFrame){};
    CHECK_EQUAL(sysGettimeofday(&frame), 0);
    CHECK_EQUAL(sysTime(&frame), 1'796'767'199);
    frame = (struct InterruptFrame){.rdi = KERNEL_ADDRESS};
    CHECK_EQUAL(sysGettimeofday(&frame), (int64_t)-EFAULT);
    CHECK_EQUAL(sysTime(&frame), (int64_t)-EFAULT);
    frame = (struct InterruptFrame){.rsi = KERNEL_ADDRESS};
    CHECK_EQUAL(sysGettimeofday(&frame), (int64_t)-EFAULT);
    int64_t seconds = 0;
    frame = (struct InterruptFrame){.rdi = address(&seconds)};
    CHECK_EQUAL(sysTime(&frame), 1'796'767'199);
    CHECK_EQUAL(seconds, 1'796'767'199);
}

static uint64_t runtimes[2];

static void runFor5Ms(void *) {
    runtimes[0] = threadRuntime(currentThread());
    core.nowNs += 5 * MS;
    runtimes[1] = threadRuntime(currentThread());
}

// Counted up to the moment asked, not to the last switch; a thread off its core keeps what it had.
TEST(threadRuntimeCountsTheRunningThreadUpToNow) {
    setUp();
    struct Thread *thread = threadMake(&core.queue, runFor5Ms, nullptr, "runs");
    REQUIRE(thread != nullptr);
    threadGet(thread);
    runQueueAdd(&core.queue, thread);
    CHECK(runQueueOnlyIdle(&core.queue));
    CHECK_EQUAL(runtimes[0], 0u);
    CHECK_EQUAL(runtimes[1], 5 * MS);
    core.nowNs += MS;
    CHECK_EQUAL(threadRuntime(thread), 5 * MS);
    threadPut(thread);
}
