#include "syscall/kernel_syscall.h"

#include "arch/fpu.h"
#include "arch/interrupt_flag.h"
#include "arch/per_core.h"
#include "arch/preempt.h"
#include "arch/spinlock.h"
#include "arch/syscall.h"
#include "irq/exceptions.h"
#include "irq/user_fault.h"
#include "lib/ratelimit.h"
#include "log/log.h"
#include "log/panic.h"
#include "mm/slab.h"
#include "proc/process.h"
#include "random/kernel_random.h"
#include "sched/kernel_sched.h"
#include "syscall/fault.h"
#include "syscall/getrandom.h"
#include "syscall/rseq.h"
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

// The running core's generator is used with interrupts off (random/kernel_random.h).
void getrandomKey(uint8_t key[CHACHA20_KEY_SIZE]) {
    uint64_t flags = cpuInterruptsSave();
    randomBytes(kernelRandom(), key, CHACHA20_KEY_SIZE);
    cpuInterruptsRestore(flags);
}

void syscallEnterFromUser(void) {
    userCyclesEnterKernel(&currentThread()->userCycles, clockTsc());
}

// Linux's do_syscall_64: interrupts on for the call, as its syscall_enter_from_user_mode turns them on; off again for
// the work before the return, which decides sysret or iret last.
bool syscallDispatch(struct InterruptFrame *frame, int64_t number) {
    syscallEnterFromUser();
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
    processExit(signal);
}

// The area whose registers this core holds, Linux's fpu_fpregs_owner_ctx.
PER_CORE static void *fpuOwner;

// Linux's fpregs_restore_userregs, the last step before user mode: the thread's registers loaded unless this core
// still holds them, then marked active here (fpregs_mark_activate). Interrupts off.
static void loadFpu(struct Thread *thread) {
    struct FpuState *fpu = &thread->fpu;
    if (fpu->area == nullptr || !fpu->needLoad) {
        return;
    }
    unsigned core = thisCoreNumber();
    if (fpuMustLoad(fpu, THIS_CORE(fpuOwner), core)) {
        fpuRestore(&fpuKernel, fpu->area);
    }
    THIS_CORE(fpuOwner) = fpu->area;
    fpu->lastCore = core;
    fpu->needLoad = false;
}

// Linux's rseq_exit_to_user_mode_restart: done at once with interrupts off, false when that worked or there was nothing
// to do. A page missing, it is done again with interrupts on, where the page can be brought in, and true says the work
// before user mode must be looked at again. The mark is cleared and the core read before interrupts go on, so a switch
// meanwhile marks the thread again and the next look writes its new core.
static bool resumeRseq(struct Thread *thread, struct InterruptFrame *frame) {
    if (!thread->rseq.switchedOut) {
        return false;
    }
    thread->rseq.switchedOut = false;
    unsigned core = thisCoreNumber();
    if (rseqResume(thread, frame, core)) {
        return false;
    }
    cpuInterruptsOn();
    if (!rseqResume(thread, frame, core)) {
        thread->fatalSignal = SIGNAL_SEGV;
    }
    cpuInterruptsOff();
    return true;
}

void syscallExitToUser(struct InterruptFrame *frame) {
    // Linux's arch_enter_from_user_mode check (under its DEBUG_ENTRY; here always, one compare): every entry from user
    // mode builds its frame at its thread's stack top, the IST's copied there, else a switch would leave it behind.
    if (frame != threadUserFrame(currentThread())) {
        panic("an entry from user mode left its frame at %p, not its thread's %p", (void *)frame,
              (void *)threadUserFrame(currentThread()));
    }
    for (;;) {
        struct Thread *thread = currentThread();
        int signal = thread->fatalSignal;
        if (signal == 0 && !needResched()) {
            if (resumeRseq(thread, frame)) {
                continue;
            }
            loadFpu(thread);
            userCyclesLeaveKernel(&thread->userCycles, clockTsc());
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
    userFaultLine(line, sizeof(line), thread->name, thread->id, frame, cr2, thisCoreNumber());
    logWriteLimitedTo(&kernelLog, &faultLimit, clockNow(), __func__, LOG_INFO, "%s", line);
    spinUnlock(&faultLock);
}

// Linux's do_user_addr_fault from its faulthandler_disabled check: a fault where nothing may sleep (an interrupt,
// preemption held off, interrupts off where it struck) is not taken, so a kernel copy there ends at its fixup. Else
// interrupts go back on for the fault, as Linux's local_irq_enable, so it can sleep for the lock and be preempted.
bool syscallPageFault(struct InterruptFrame *frame, uint64_t cr2) {
    struct Thread *thread = currentThread();
    if (inInterrupt() || thread->space == nullptr || preemptCountValue() != 0 ||
        (frame->rflags & CPU_FLAGS_INTERRUPTS) == 0) {
        return false;
    }
    bool mayWait = (frame->cs & 3) != 0 || exceptionsHasFixup(frame->rip);
    cpuInterruptsOn();
    enum AddressSpaceFault result = faultUserMemory(thread->space, cr2, frame->errorCode, mayWait);
    cpuInterruptsOff();
    if (result != FAULT_OUT_OF_MEMORY || (frame->cs & 3) == 0) {
        return result == FAULT_HANDLED;
    }
    thread->fatalSignal = SIGNAL_KILL;
    if (spinTryLock(&faultLock)) {
        // Linux's oom_kill_process line, its start.
        logWriteLimitedTo(&kernelLog, &faultLimit, clockNow(), __func__, LOG_ERR,
                          "Out of memory: Killed process %u (%s)", thread->process->id, thread->name);
        spinUnlock(&faultLock);
    }
    return true;
}

// A user thread's first code in the kernel, Linux's ret_from_fork for a user task: its frame already written, the
// work done, then iret to user mode.
static void enterUser(void *) {
    struct InterruptFrame *frame = threadUserFrame(currentThread());
    cpuInterruptsOff();
    syscallExitToUser(frame);
    syscallReturnToUser(frame);
}

// XSAVE's areas must be 64-byte aligned; kmalloc aligns a power of two to itself, and every area is 512 bytes or more.
static constexpr uintptr_t FPU_AREA_ALIGN = 64;

struct Thread *userThreadCreateOn(unsigned core, struct AddressSpace *space, uint64_t rip, uint64_t rsp,
                                  const char *name) {
    void *area = kmalloc(fpuKernel.size, GFP_KERNEL);
    if (area == nullptr) {
        return nullptr;
    }
    if ((uintptr_t)area % FPU_AREA_ALIGN != 0) {
        panic("an FPU area of %u bytes at %p, not 64-byte aligned", fpuKernel.size, area);
    }
    struct Process *process = kzalloc(sizeof(*process), GFP_KERNEL);
    struct Thread *thread = process != nullptr ? threadCreateOn(core, enterUser, nullptr, name) : nullptr;
    if (thread == nullptr) {
        kfree(process);
        kfree(area);
        return nullptr;
    }
    processStart(process, thread);
    fpuInitArea(&fpuKernel, area);
    thread->fpu = fpuFreshState(area);
    threadSetSpace(thread, space);
    *threadUserFrame(thread) = syscallUserFrame(rip, rsp);
    return thread;
}
