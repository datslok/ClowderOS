// The kernel's threads on each core's run queue (sched/kernel_sched.h).
#include "sched/kernel_sched.h"

#include "arch/per_core.h"
#include "arch/preempt.h"
#include "irq/apic.h"
#include "irq/exceptions.h"
#include "irq/vectors.h"
#include "lib/format.h"
#include "log/panic.h"
#include "mm/slab.h"
#include "mm/vmalloc.h"
#include "smp/cores.h"
#include "smp/kernel_stop.h"
#include "time/kernel_clock.h"
#include "time/kernel_timer.h"

PER_CORE static struct RunQueue runQueue;
PER_CORE static struct Thread idleThread;
PER_CORE static struct TimerEvent sliceTimer;

// Each core's queue by number, Linux's cpu_rq: possible entries, from the boot core's start.
static struct RunQueue **runQueues;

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

// The context is the queue's core number.
static void kick(void *context, struct RunQueue *) {
    apicSendIpi(smpCoresKnown().apicIds[(uintptr_t)context], VECTOR_RESCHEDULE);
}

// Linux's sysvec_reschedule_ipi: the EOI first, so a kick sent while the list is taken has its own interrupt come.
static void kickInterrupt(struct InterruptFrame *) {
    apicEoi();
    runQueueKicked(THIS_CORE_POINTER(runQueue));
}

// The boot core's first: the table of queues and the kick's vector, shared by every core.
static void startTable(void) {
    runQueues = kzalloc(smpCores.possible * sizeof(*runQueues), GFP_KERNEL);
    if (runQueues == nullptr) {
        panic("sched: no memory for %u cores' run queues", smpCores.possible);
    }
    irqSetHandler(VECTOR_RESCHEDULE, kickInterrupt);
}

// EEVDF's base slice scales with the cores the boot starts, as Linux's with those online once all are up.
void schedStartCore(void) {
    uintptr_t top = exceptionsStackTop((uintptr_t)__builtin_frame_address(0));
    if (top == 0) {
        panic("sched: this core's stack is not watched");
    }
    unsigned core = thisCoreNumber();
    if (core == 0) {
        startTable();
    }
    char name[THREAD_NAME_SIZE];
    formatText(name, sizeof(name), "swapper/%u", core);
    struct Thread *idle = THIS_CORE_POINTER(idleThread);
    threadAdopt(idle, name, (void *)(top - KERNEL_STACK_SIZE));
    *THIS_CORE_POINTER(sliceTimer) = (struct TimerEvent){.expire = sliceExpire};
    struct RunQueue *queue = THIS_CORE_POINTER(runQueue);
    runQueueInit(queue, idle,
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
                     .kick = kick,
                     .context = (void *)(uintptr_t)core,
                 },
                 fairBaseSlice(smpCores.started));
    __atomic_store_n(&runQueues[core], queue, __ATOMIC_RELEASE);
}

uint64_t schedBaseSlice(void) {
    return THIS_CORE_POINTER(runQueue)->fair.baseSlice;
}

struct RunQueue *runQueueThisCore(void) {
    return THIS_CORE_POINTER(runQueue);
}

struct Thread *currentThread(void) {
    return THIS_CORE(runQueue).current;
}

struct Thread *threadCreate(ThreadFunction *function, void *argument, const char *name) {
    return threadMake(THIS_CORE_POINTER(runQueue), function, argument, name);
}

struct Thread *threadCreateOn(unsigned core, ThreadFunction *function, void *argument, const char *name) {
    struct RunQueue *queue = core < smpCores.possible ? __atomic_load_n(&runQueues[core], __ATOMIC_ACQUIRE) : nullptr;
    return queue != nullptr ? threadMake(queue, function, argument, name) : nullptr;
}

void threadWakeNew(struct Thread *thread) {
    runQueueAdd(thread->queue, thread);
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

struct RunQueueWakes schedWakes(unsigned core) {
    struct RunQueue *queue = core < smpCores.possible ? __atomic_load_n(&runQueues[core], __ATOMIC_ACQUIRE) : nullptr;
    if (queue == nullptr) {
        return (struct RunQueueWakes){};
    }
    return (struct RunQueueWakes){
        .local = __atomic_load_n(&queue->wakes.local, __ATOMIC_RELAXED),
        .remote = __atomic_load_n(&queue->wakes.remote, __ATOMIC_RELAXED),
        .listed = __atomic_load_n(&queue->wakes.listed, __ATOMIC_RELAXED),
    };
}

void preemptSchedule(void) {
    threadPreempt();
}

void preemptScheduleIrq(void) {
    threadPreemptIrq();
}
