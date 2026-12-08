#include "syscall/usage.h"

#include "arch/page.h"
#include "arch/user_access.h"
#include "lib/errno.h"
#include "mm/address_space.h"
#include "sched/thread.h"
#include "syscall/handlers.h"
#include "time/kernel_clock.h"

// The process is its one thread until clone(2). Major faults and blocks stay 0 until files come from a disk.
static struct Rusage usageOf(struct Thread *thread) {
    struct CpuTime time = threadCpuTime(thread);
    return (struct Rusage){
        .user = timevalFrom(time.userNs),
        .system = timevalFrom(time.systemNs),
        .peakMemory = (int64_t)(addressSpacePeakPages(thread->space) * (PAGE_SIZE / 1024)),
        .minorFaults = (int64_t)thread->minorFaults,
        .voluntarySwitches = (int64_t)thread->voluntarySwitches,
        .involuntarySwitches = (int64_t)thread->involuntarySwitches,
    };
}

// No process has children until fork(2), so theirs is all 0.
int64_t sysGetrusage(struct InterruptFrame *frame) {
    int32_t who = (int32_t)syscallArgument(frame, 0);
    if (who != RUSAGE_SELF && who != RUSAGE_CHILDREN && who != RUSAGE_THREAD) {
        return -EINVAL;
    }
    const struct Rusage usage = who == RUSAGE_CHILDREN ? (struct Rusage){} : usageOf(currentThread());
    return copyToUser(syscallArgument(frame, 1), &usage, sizeof(usage)) != 0 ? -EFAULT : 0;
}

// A process has one thread until clone(2), so its time is that thread's, and no children until fork(2). The answer
// counts from the boot, as Linux 2.4's; a point times(2) leaves open, and Linux now starts 2^32 / HZ - 300 seconds
// earlier to find code its jiffies' wrap breaks.
int64_t sysTimes(struct InterruptFrame *frame) {
    uint64_t to = syscallArgument(frame, 0);
    if (to != 0) {
        struct CpuTime time = threadCpuTime(currentThread());
        const struct Tms tms = {
            .user = (int64_t)(time.userNs / NS_PER_CLOCK_TICK),
            .system = (int64_t)(time.systemNs / NS_PER_CLOCK_TICK),
        };
        if (copyToUser(to, &tms, sizeof(tms)) != 0) {
            return -EFAULT;
        }
    }
    return (int64_t)(clockNow() / NS_PER_CLOCK_TICK);
}
