#include "syscall/clock.h"

#include "arch/user_access.h"
#include "lib/errno.h"
#include "lib/time_units.h"
#include "proc/process.h"
#include "sched/kernel_sched.h"
#include "syscall/handlers.h"
#include "time/kernel_clock.h"
#include "time/kernel_real_time.h"

// Linux's same_thread_group; a kernel thread is a process of its own.
static bool sameProcess(const struct Thread *first, const struct Thread *second) {
    return first == second || (first->process != nullptr && first->process == second->process);
}

static bool leadsProcess(const struct Thread *thread) {
    return thread->process == nullptr || thread->process->id == thread->id;
}

// Linux's pid_for_clock: another process by its ID, a thread only of the caller's process. Reading, not asking the
// resolution, a thread may also name its process by its own ID.
static bool mayRead(const struct Thread *thread, bool perThread, bool reading) {
    if (perThread) {
        return sameProcess(thread, currentThread());
    }
    return leadsProcess(thread) || (reading && thread == currentThread());
}

// A negative clock ID's CPU time. A process has one thread until clone(2), so its time is that thread's. Only the
// scheduler's time (CPUCLOCK_SCHED), what clock_getcpuclockid(3) and pthread_getcpuclockid(3) ask for: Linux's other
// two need the time in user mode counted apart (ROADMAP.md), and are -EINVAL until then. So is a device's clock
// (CLOCKFD, 3), as no file descriptor has one.
static int readCpuClock(int32_t clock, bool reading, uint64_t *ns) {
    if ((clock & CPUCLOCK_CLOCK_MASK) != CPUCLOCK_SCHED) {
        return -EINVAL;
    }
    uint32_t id = ~(uint32_t)(clock >> 3);
    if (id == 0) {
        *ns = threadRuntime(currentThread());
        return 0;
    }
    struct Thread *thread = threadFind(id);
    if (thread == nullptr) {
        return -EINVAL;
    }
    int error = mayRead(thread, (clock & CPUCLOCK_PERTHREAD_MASK) != 0, reading) ? 0 : -EINVAL;
    if (error == 0) {
        *ns = threadRuntime(thread);
    }
    threadPut(thread);
    return error;
}

// Coarse clocks are exact: Linux's are the last tick's time, and there is no tick. Nothing slews the clock and nothing
// suspends the machine yet, so the raw clock and the one counting suspends are the monotonic one; atomic time (TAI) is
// UTC until someone sets its offset, as Linux starts. The alarm clocks (8, 9) are -EINVAL, as Linux's without an RTC
// that can wake the machine; 10 is a clock Linux removed; the auxiliary ones from 16 are off in Linux by default.
static int readClock(int32_t clock, bool reading, uint64_t *ns) {
    if (clock < 0) {
        return readCpuClock(clock, reading, ns);
    }
    switch (clock) {
    case CLOCK_REALTIME:
    case CLOCK_REALTIME_COARSE:
    case CLOCK_TAI:
        *ns = realTimeNow();
        return 0;
    case CLOCK_MONOTONIC:
    case CLOCK_MONOTONIC_RAW:
    case CLOCK_MONOTONIC_COARSE:
    case CLOCK_BOOTTIME:
        *ns = clockNow();
        return 0;
    case CLOCK_PROCESS_CPUTIME_ID:
    case CLOCK_THREAD_CPUTIME_ID:
        *ns = threadRuntime(currentThread());
        return 0;
    default:
        return -EINVAL;
    }
}

static int64_t copyTimespec(uint64_t to, uint64_t ns) {
    const struct Timespec time = {
        .seconds = (int64_t)(ns / NS_PER_SECOND),
        .nanoseconds = (int64_t)(ns % NS_PER_SECOND),
    };
    return copyToUser(to, &time, sizeof(time)) != 0 ? -EFAULT : 0;
}

int64_t sysClockGettime(struct InterruptFrame *frame) {
    uint64_t ns;
    int error = readClock((int32_t)syscallArgument(frame, 0), true, &ns);
    return error != 0 ? error : copyTimespec(syscallArgument(frame, 1), ns);
}

// 1 ns for every clock, as Linux's with high-resolution timers. Linux's coarse ones say a tick (1 to 10 ms); ours are
// as fine as the rest, and Wine takes them only when they are 1 ms or finer.
int64_t sysClockGetres(struct InterruptFrame *frame) {
    uint64_t ns;
    int error = readClock((int32_t)syscallArgument(frame, 0), false, &ns);
    uint64_t to = syscallArgument(frame, 1);
    if (error != 0 || to == 0) {
        return error;
    }
    return copyTimespec(to, 1);
}

// The kernel's time zone is 0, as Linux's until settimeofday(2).
int64_t sysGettimeofday(struct InterruptFrame *frame) {
    uint64_t timeAddress = syscallArgument(frame, 0);
    uint64_t zoneAddress = syscallArgument(frame, 1);
    if (timeAddress != 0) {
        uint64_t ns = realTimeNow();
        const struct Timeval time = {
            .seconds = (int64_t)(ns / NS_PER_SECOND),
            .microseconds = (int64_t)(ns % NS_PER_SECOND / NS_PER_US),
        };
        if (copyToUser(timeAddress, &time, sizeof(time)) != 0) {
            return -EFAULT;
        }
    }
    const struct Timezone zone = {};
    return zoneAddress != 0 && copyToUser(zoneAddress, &zone, sizeof(zone)) != 0 ? -EFAULT : 0;
}

int64_t sysTime(struct InterruptFrame *frame) {
    int64_t seconds = (int64_t)(realTimeNow() / NS_PER_SECOND);
    uint64_t to = syscallArgument(frame, 0);
    return to != 0 && copyToUser(to, &seconds, sizeof(seconds)) != 0 ? -EFAULT : seconds;
}
