#include "syscall/kernel_syscall.h"

#include "arch/interrupt_flag.h"
#include "arch/preempt.h"
#include "arch/spinlock.h"
#include "arch/syscall.h"
#include "lib/ratelimit.h"
#include "log/log.h"
#include "sched/kernel_sched.h"
#include "syscall/syscall.h"
#include "time/kernel_clock.h"

// Calls not answered, logged where Linux logs nothing: a program's first missing call is what to build next.
// Rate-limited as Linux's printk_ratelimited, its lock tried, never waited on, as Linux's ___ratelimit: a line lost
// to another core's is a line of the same storm.
static struct SpinLock unknownLock;
static struct RateLimit unknownLimit = RATE_LIMIT_DEFAULT;

static void reportUnknown(int64_t number) {
    if (!spinTryLock(&unknownLock)) {
        return;
    }
    const char *name = syscallName(number);
    logWriteLimitedTo(&kernelLog, &unknownLimit, clockNow(), __func__, LOG_WARNING,
                      "%s: system call %lld (%s) not implemented", currentThread()->name, (long long)number,
                      name != nullptr ? name : "no such call");
    spinUnlock(&unknownLock);
}

// Linux's do_syscall_64: interrupts on for the call, as its syscall_enter_from_user_mode turns them on; off again for
// the work before the return, which decides sysret or iret last.
bool syscallDispatch(struct InterruptFrame *frame, int64_t number) {
    cpuInterruptsOn();
    if (!syscallRun(syscallHandlers, frame, number)) {
        reportUnknown(number);
    }
    cpuInterruptsOff();
    syscallExitToUser(frame);
    return syscallCanSysret(frame);
}

void syscallExitToUser(struct InterruptFrame *frame) {
    (void)frame;
    while (needResched()) {
        cpuInterruptsOn();
        threadSchedule();
        cpuInterruptsOff();
    }
}

// A user thread's first code in the kernel, Linux's ret_from_fork for a user task: its frame already written, the
// work done, then iret to user mode.
static void enterUser(void *) {
    struct InterruptFrame *frame = threadUserFrame(currentThread());
    cpuInterruptsOff();
    syscallExitToUser(frame);
    syscallReturnToUser(frame);
}

struct Thread *userThreadCreateOn(unsigned core, struct AddressSpace *space, uint64_t rip, uint64_t rsp,
                                  const char *name) {
    struct Thread *thread = threadCreateOn(core, enterUser, nullptr, name);
    if (thread == nullptr) {
        return nullptr;
    }
    threadSetSpace(thread, space);
    *threadUserFrame(thread) = syscallUserFrame(rip, rsp);
    return thread;
}
