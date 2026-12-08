#include "syscall/clock.h"

#include "arch/user_access.h"
#include "lib/errno.h"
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

// Linux's cpu_clock_sample. Its CPUCLOCK_PROF adds up sampled ticks; ours are measured, and add up to the runtime.
static uint64_t cpuClockOf(struct Thread *thread, int32_t which) {
    return which == CPUCLOCK_VIRT ? threadCpuTime(thread).userNs : threadRuntime(thread);
}

// A negative clock ID's CPU time. A process has one thread until clone(2), so its time is that thread's. A device's
// clock (CLOCKFD, 3) is -EINVAL, as no file descriptor has one.
static int readCpuClock(int32_t clock, bool reading, uint64_t *ns) {
    int32_t which = clock & CPUCLOCK_CLOCK_MASK;
    if (which >= CPUCLOCK_MAX) {
        return -EINVAL;
    }
    uint32_t id = ~(uint32_t)(clock >> 3);
    if (id == 0) {
        *ns = cpuClockOf(currentThread(), which);
        return 0;
    }
    struct Thread *thread = threadFind(id);
    if (thread == nullptr) {
        return -EINVAL;
    }
    int error = mayRead(thread, (clock & CPUCLOCK_PERTHREAD_MASK) != 0, reading) ? 0 : -EINVAL;
    if (error == 0) {
        *ns = cpuClockOf(thread, which);
    }
    threadPut(thread);
    return error;
}

// The alarm clocks (8, 9) are -EINVAL, as Linux's without an RTC that can wake the machine; 10 is a clock Linux
// removed; the auxiliary ones from 16 are off in Linux by default.
static int readClock(int32_t clock, bool reading, uint64_t *ns) {
    if (clock < 0) {
        return readCpuClock(clock, reading, ns);
    }
    if (clockIsIn(clock, DATE_CLOCKS)) {
        *ns = realTimeNow();
    } else if (clockIsIn(clock, BOOT_CLOCKS)) {
        *ns = clockNow();
    } else if (clock == CLOCK_PROCESS_CPUTIME_ID || clock == CLOCK_THREAD_CPUTIME_ID) {
        *ns = threadRuntime(currentThread());
    } else {
        return -EINVAL;
    }
    return 0;
}

static int64_t copyTimespec(uint64_t to, uint64_t ns) {
    const struct Timespec time = timespecFrom(ns);
    return copyToUser(to, &time, sizeof(time)) != 0 ? -EFAULT : 0;
}

int64_t sysClockGettime(struct InterruptFrame *frame) {
    uint64_t ns;
    int error = readClock((int32_t)syscallArgument(frame, 0), true, &ns);
    return error != 0 ? error : copyTimespec(syscallArgument(frame, 1), ns);
}

int64_t sysClockGetres(struct InterruptFrame *frame) {
    uint64_t ns;
    int error = readClock((int32_t)syscallArgument(frame, 0), false, &ns);
    uint64_t to = syscallArgument(frame, 1);
    if (error != 0 || to == 0) {
        return error;
    }
    return copyTimespec(to, CLOCK_RESOLUTION_NS);
}

int64_t sysGettimeofday(struct InterruptFrame *frame) {
    uint64_t timeAddress = syscallArgument(frame, 0);
    uint64_t zoneAddress = syscallArgument(frame, 1);
    if (timeAddress != 0) {
        const struct Timeval time = timevalFrom(realTimeNow());
        if (copyToUser(timeAddress, &time, sizeof(time)) != 0) {
            return -EFAULT;
        }
    }
    const struct Timezone zone = {};
    return zoneAddress != 0 && copyToUser(zoneAddress, &zone, sizeof(zone)) != 0 ? -EFAULT : 0;
}

int64_t sysTime(struct InterruptFrame *frame) {
    int64_t seconds = timespecFrom(realTimeNow()).seconds;
    uint64_t to = syscallArgument(frame, 0);
    return to != 0 && copyToUser(to, &seconds, sizeof(seconds)) != 0 ? -EFAULT : seconds;
}
