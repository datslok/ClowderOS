// The kernel's threads on each core's run queue (sched/kernel_sched.h).
#include "sched/kernel_sched.h"

#include "arch/per_core.h"
#include "arch/preempt.h"
#include "irq/exceptions.h"
#include "lib/format.h"
#include "log/panic.h"
#include "mm/slab.h"
#include "mm/vmalloc.h"
#include "smp/cores.h"
#include "time/kernel_clock.h"
#include "time/kernel_timer.h"

PER_CORE static struct RunQueue runQueue;
PER_CORE static struct Thread idleThread;
PER_CORE static struct TimerEvent sliceTimer;

static void *allocateStack(void *) {
    return vzalloc(KERNEL_STACK_SIZE);
}

static void freeStack(void *, void *stack) {
    vfree(stack);
}

static struct Thread *allocateThread(void *) {
    return kzalloc(sizeof(struct Thread), GFP_KERNEL);
}

static void freeThread(void *, struct Thread *thread) {
    kfree(thread);
}

// Linux's words, from schedule_debug.
static void stackCorrupted(void *, struct Thread *thread) {
    panic("corrupted stack end detected inside scheduler (%s)", thread->name);
}

// Linux's __schedule_bug, its "BUG: scheduling while atomic: comm/pid/count" without the pid, until processes.
static void schedulingWhileAtomic(void *, struct Thread *thread, uint64_t count) {
    panic("scheduling while atomic: %s/0x%08llx", thread->name, (unsigned long long)count);
}

static void running(void *, struct Thread *thread) {
    exceptionsWatchTask((uintptr_t)thread->stack, (uintptr_t)thread->stack + KERNEL_STACK_SIZE);
}

static uint64_t now(void *) {
    return clockNow();
}

static void sliceExpire(struct TimerEvent *, uint64_t) {
    runQueueSliceExpired(THIS_CORE_POINTER(runQueue));
}

static void armSlice(void *, uint64_t deadlineNs) {
    timerArm(THIS_CORE_POINTER(sliceTimer), deadlineNs);
}

static void disarmSlice(void *) {
    timerDisarm(THIS_CORE_POINTER(sliceTimer));
}

// EEVDF's base slice scales with the cores the boot starts, as Linux's with those online once all are up.
void schedStartCore(void) {
    uintptr_t top = exceptionsStackTop((uintptr_t)__builtin_frame_address(0));
    if (top == 0) {
        panic("sched: this core's stack is not watched");
    }
    char name[THREAD_NAME_SIZE];
    formatText(name, sizeof(name), "swapper/%u", thisCoreNumber());
    struct Thread *idle = THIS_CORE_POINTER(idleThread);
    threadAdopt(idle, name, (void *)(top - KERNEL_STACK_SIZE));
    *THIS_CORE_POINTER(sliceTimer) = (struct TimerEvent){.expire = sliceExpire};
    runQueueInit(THIS_CORE_POINTER(runQueue), idle,
                 (struct RunQueueHooks){
                     .allocateStack = allocateStack,
                     .freeStack = freeStack,
                     .allocateThread = allocateThread,
                     .freeThread = freeThread,
                     .stackCorrupted = stackCorrupted,
                     .schedulingWhileAtomic = schedulingWhileAtomic,
                     .running = running,
                     .now = now,
                     .armSlice = armSlice,
                     .disarmSlice = disarmSlice,
                 },
                 fairBaseSlice(smpCores.started));
}

uint64_t schedBaseSlice(void) {
    return THIS_CORE_POINTER(runQueue)->fair.baseSlice;
}

struct Thread *currentThread(void) {
    return THIS_CORE(runQueue).current;
}

struct Thread *threadCreate(ThreadFunction *function, void *argument, const char *name) {
    return threadMake(THIS_CORE_POINTER(runQueue), function, argument, name);
}

void threadWake(struct Thread *thread) {
    runQueueAdd(THIS_CORE_POINTER(runQueue), thread);
}

void threadYield(void) {
    runQueueYield(THIS_CORE_POINTER(runQueue));
}

void threadExit(void) {
    runQueueExit(THIS_CORE_POINTER(runQueue));
}

bool schedOnlyIdle(void) {
    return runQueueOnlyIdle(THIS_CORE_POINTER(runQueue));
}

bool schedSliceArmed(void) {
    return THIS_CORE_POINTER(runQueue)->sliceArmed;
}

void preemptSchedule(void) {
    runQueuePreempt(THIS_CORE_POINTER(runQueue));
}

void preemptScheduleIrq(void) {
    runQueuePreemptIrq(THIS_CORE_POINTER(runQueue));
}
