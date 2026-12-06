#include "syscall/kernel_syscall.h"

#include "arch/interrupt_flag.h"
#include "arch/per_core.h"
#include "arch/preempt.h"
#include "arch/spinlock.h"
#include "arch/syscall.h"
#include "irq/user_fault.h"
#include "lib/ratelimit.h"
#include "log/log.h"
#include "log/panic.h"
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

// Linux's get_signal for a fatal one, its default action: the thread ends, its exit code the signal (no core dump:
// Linux's default RLIMIT_CORE is 0).
[[noreturn]] static void dieOf(int signal) {
    currentThread()->exitCode = signal;
    threadExit();
}

void syscallExitToUser(struct InterruptFrame *frame) {
    // Linux's arch_enter_from_user_mode check (under its DEBUG_ENTRY; here always, one compare): every entry from user
    // mode builds its frame at its thread's stack top, the IST's copied there, else a switch would leave it behind.
    if (frame != threadUserFrame(currentThread())) {
        panic("an entry from user mode left its frame at %p, not its thread's %p", (void *)frame,
              (void *)threadUserFrame(currentThread()));
    }
    for (;;) {
        int signal = currentThread()->fatalSignal;
        if (signal == 0 && !needResched()) {
            return;
        }
        cpuInterruptsOn();
        if (signal != 0) {
            dieOf(signal);
        }
        threadSchedule();
        cpuInterruptsOff();
    }
}

// The fault lines, as Linux's printk_ratelimit, with the unknown calls' lock-free try.
static struct SpinLock faultLock;
static struct RateLimit faultLimit = RATE_LIMIT_DEFAULT;

void syscallUserFault(struct InterruptFrame *frame, uint64_t cr2) {
    struct Thread *thread = currentThread();
    thread->fatalSignal = userFaultSignal((unsigned)frame->vector);
    if (!spinTryLock(&faultLock)) {
        return;
    }
    // Linux's lines are about 150 characters; the name is at most 15.
    char line[256];
    userFaultLine(line, sizeof(line), thread->name, frame, cr2, thisCoreNumber());
    logWriteLimitedTo(&kernelLog, &faultLimit, clockNow(), __func__, LOG_INFO, "%s", line);
    spinUnlock(&faultLock);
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
