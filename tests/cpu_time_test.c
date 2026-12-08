// A thread's time in user mode and in the kernel (sched/cpu_time.h, threadCpuTime), and times(2) against Linux master's
// (Dec 2026) kernel/sys.c. The ways in and out of the kernel are the boot test's (tests/programs/clock_check.c). The
// fake core's TSC counts 2 cycles a nanosecond.
#include "fake_core.h"
#include "lib/errno.h"
#include "sched/cpu_time.h"
#include "syscall/handlers.h"
#include "syscall/usage.h"
#include "test.h"

static constexpr uint64_t KERNEL_ADDRESS = 0xffff800000000000;
static constexpr uint64_t START_NS = 1'000'000'000;
static constexpr uint64_t MS = 1'000'000;

static struct FakeCore core;

TEST(userCyclesAddUpTheStretchesInUserMode) {
    struct UserCycles cycles = {};
    userCyclesLeaveKernel(&cycles, 1000);
    userCyclesEnterKernel(&cycles, 1300);
    CHECK_EQUAL(userCyclesAt(&cycles, 5000), 300u);
    // Another core, whose TSC is elsewhere.
    userCyclesLeaveKernel(&cycles, 700);
    userCyclesEnterKernel(&cycles, 750);
    CHECK_EQUAL(userCyclesAt(&cycles, 5000), 350u);
}

TEST(userCyclesOfAThreadInUserModeCountUpToNow) {
    struct UserCycles cycles = {.balance = 300};
    userCyclesLeaveKernel(&cycles, 2000);
    CHECK_EQUAL(userCyclesAt(&cycles, 2050), 350u);
    // The reader's TSC was read just before the thread left the kernel.
    CHECK_EQUAL(userCyclesAt(&cycles, 1990), 290u);
    CHECK_EQUAL(userCyclesAt(&cycles, 1600), 0u);
}

static void checkSplit(const struct CpuTime *told, uint64_t userNs, uint64_t systemNs) {
    CHECK_EQUAL(told->userNs, userNs);
    CHECK_EQUAL(told->systemNs, systemNs);
}

// Linux's two promises for cputime_adjust: the parts add up to the runtime, and neither goes back.
TEST(cpuTimeSplitAddsUpAndNeverGoesBack) {
    struct CpuTime told = {};
    cpuTimeSplit(&told, 100, 30);
    checkSplit(&told, 30, 70);
    // More user time than there is: the kernel's part stays.
    cpuTimeSplit(&told, 120, 90);
    checkSplit(&told, 50, 70);
    // Less than was told: the user's part stays.
    cpuTimeSplit(&told, 130, 40);
    checkSplit(&told, 50, 80);
    // No more runtime than was told: the last answer.
    cpuTimeSplit(&told, 130, 60);
    checkSplit(&told, 50, 80);
    cpuTimeSplit(&told, 110, 60);
    checkSplit(&told, 50, 80);
}

static struct CpuTime seen[2];

// 4 ms in user mode, 1 ms in the kernel; then 2 ms more in user mode, read as another core would.
static void runInBothModes(void *) {
    struct Thread *thread = currentThread();
    userCyclesLeaveKernel(&thread->userCycles, core.nowNs * 2);
    core.nowNs += 4 * MS;
    userCyclesEnterKernel(&thread->userCycles, core.nowNs * 2);
    core.nowNs += MS;
    seen[0] = threadCpuTime(thread);
    userCyclesLeaveKernel(&thread->userCycles, core.nowNs * 2);
    core.nowNs += 2 * MS;
    seen[1] = threadCpuTime(thread);
    userCyclesEnterKernel(&thread->userCycles, core.nowNs * 2);
}

TEST(threadCpuTimeSplitsTheRuntimeUpToNow) {
    fakeCoreStart(&core, 2'100'000, START_NS);
    struct Thread *thread = threadMake(&core.queue, runInBothModes, nullptr, "both");
    REQUIRE(thread != nullptr);
    threadGet(thread);
    runQueueAdd(&core.queue, thread);
    checkSplit(&seen[0], 4 * MS, MS);
    checkSplit(&seen[1], 6 * MS, MS);
    core.nowNs += MS;
    struct CpuTime after = threadCpuTime(thread);
    checkSplit(&after, 6 * MS, MS);
    threadPut(thread);
}

// USER_HZ is 100, so a tick is 10 ms, cut; the tests' kernel clock reads 0.
TEST(timesTellsClockTicks) {
    fakeCoreStart(&core, 2'100'000, START_NS);
    CHECK_EQUAL(syscallHandlers[100], sysTimes);
    currentThread()->fair.sumExecRuntime = 100 * MS;
    currentThread()->userCycles.balance = 2 * 69 * MS;
    struct Tms tms = {.user = -1, .system = -1, .childrenUser = -1, .childrenSystem = -1};
    struct InterruptFrame frame = {.rdi = (uint64_t)(uintptr_t)&tms};
    CHECK_EQUAL(sysTimes(&frame), 0);
    CHECK_EQUAL(tms.user, 6);
    CHECK_EQUAL(tms.system, 3);
    CHECK_EQUAL(tms.childrenUser, 0);
    CHECK_EQUAL(tms.childrenSystem, 0);
    frame.rdi = 0;
    CHECK_EQUAL(sysTimes(&frame), 0);
    frame.rdi = KERNEL_ADDRESS;
    CHECK_EQUAL(sysTimes(&frame), (int64_t)-EFAULT);
}
