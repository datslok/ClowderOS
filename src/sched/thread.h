// Kernel threads on one core and the scheduler choosing among them (docs/research/SCHEDULER.md): a thread is its own
// kernel stack plus this struct; a core's run queue holds its runnable threads in EEVDF's queue (sched/fair.h) and
// runs the one it picks, or the core's idle thread when none is queued. A thread runs until it yields, exits, or is
// preempted: the slice's timer, armed only while another thread waits, asks for a switch, taken where nothing holds
// preemption off (arch/preempt.h). Pure: memory, the clock and the timer come through the caller's hooks, so the
// Windows tests run real threads on heap stacks with a fake clock.
//
// A queue is its core's own: the reschedule a function asks for is the running core's, so each is called on the
// queue's own core. Waking a thread from another core is the scheduler's next stage (ROADMAP.md).
#pragma once

#include "arch/spinlock.h"
#include "mm/layout.h"
#include "sched/fair.h"

#include <stddef.h>
#include <stdint.h>

// A thread's stack is KERNEL_STACK_SIZE (mm/layout.h), as every core's and the boot's: an adopted one is the same.
// Linux's STACK_END_MAGIC, written at a stack's lowest word and checked at each switch away: a write that skipped the
// guard page is caught there.
static constexpr uint64_t STACK_END_MAGIC = 0x57AC6E9D;
// Linux's TASK_COMM_LEN: 15 characters and the null.
static constexpr size_t THREAD_NAME_SIZE = 16;
// Linux's NR_CACHED_STACKS: freed stacks a core keeps, as vmalloc is slow and enough vfrees force a TLB flush.
static constexpr size_t STACK_CACHE_SIZE = 2;
// The slice's timer, as Linux's hrtick_start: never sooner than 10 us ("that just doesn't make sense and can cause
// timer DoS"), and not moved for a change of 5 us or less (hrtick_needs_rearm).
static constexpr uint64_t SLICE_TIMER_MIN_NS = 10'000;
static constexpr uint64_t SLICE_TIMER_SLACK_NS = 5'000;

enum ThreadState {
    // Made, never queued: placed as new when first added.
    THREAD_NEW,
    THREAD_READY,
    THREAD_RUNNING,
    THREAD_DEAD,
};

typedef void ThreadFunction(void *argument);

struct RunQueue;

struct Thread {
    // Where the switch left the stack, while the thread is not running.
    uintptr_t stackPointer;
    // The stack's lowest byte, KERNEL_STACK_SIZE bytes below its top.
    void *stack;
    enum ThreadState state;
    // Its place in EEVDF's queue; the idle thread has none in use.
    struct FairEntity fair;
    struct RunQueue *queue;
    ThreadFunction *function;
    void *argument;
    char name[THREAD_NAME_SIZE];
};

// Where threads, stacks and time come from, and what the queue reports.
struct RunQueueHooks {
    // KERNEL_STACK_SIZE bytes, zeroed; nullptr when memory runs out.
    void *(*allocateStack)(void *context);
    void (*freeStack)(void *context, void *stack);
    // A zeroed thread; nullptr when memory runs out.
    struct Thread *(*allocateThread)(void *context);
    void (*freeThread)(void *context, struct Thread *thread);
    // A thread's stack end found overwritten as it switched away: the kernel panics.
    void (*stackCorrupted)(void *context, struct Thread *thread);
    // The scheduler entered while something else holds preemption off (count, without the reschedule bit, is not
    // PREEMPT_OFFSET): the kernel panics, Linux's "scheduling while atomic".
    void (*schedulingWhileAtomic)(void *context, struct Thread *thread, uint64_t count);
    // The thread now running, once on its stack, so the kernel watches that stack's guard page.
    void (*running)(void *context, struct Thread *thread);
    // The clock, in nanoseconds.
    uint64_t (*now)(void *context);
    // The slice's timer on this core: armed for the clock's deadlineNs, replacing what it held, or disarmed. Its
    // expiry calls runQueueSliceExpired from its interrupt.
    void (*armSlice)(void *context, uint64_t deadlineNs);
    void (*disarmSlice)(void *context);
    void *context;
};

struct RunQueue {
    // Linux's rq->lock: taken with interrupts off, held across a switch and released by the thread switched to.
    struct SpinLock lock;
    struct FairQueue fair;
    struct Thread *current;
    // Runs when nothing is queued; never in the fair queue.
    struct Thread *idle;
    // An exited thread, freed by the next one once nothing runs on its stack, as Linux's finish_task_switch.
    struct Thread *dead;
    // The slice's timer as last armed: only while more than one thread is queued and one of them runs.
    uint64_t sliceDeadline;
    bool sliceArmed;
    void *cachedStacks[STACK_CACHE_SIZE];
    size_t cachedCount;
    struct RunQueueHooks hooks;
};

// The context already running (a core's boot stack, with stack its lowest byte) as a thread: the core's idle thread.
void threadAdopt(struct Thread *thread, const char *name, void *stack);

// A core's queue, idle (adopted) running; baseSlice is EEVDF's (fairBaseSlice).
void runQueueInit(struct RunQueue *queue, struct Thread *idle, struct RunQueueHooks hooks, uint64_t baseSlice);

// A thread that will run function(argument) on queue once added, then exit, at nice 0; nullptr when memory runs out,
// with nothing kept. name is truncated to THREAD_NAME_SIZE - 1 characters.
struct Thread *threadMake(struct RunQueue *queue, ThreadFunction *function, void *argument, const char *name);

// Queued: a new thread at V with half a slice's deadline. The idle thread running is preempted at once, when
// preemption allows; another thread gets the slice's timer, now that two share the core.
void runQueueAdd(struct RunQueue *queue, struct Thread *thread);

// Linux's sched_yield: the running thread gives up the rest of its slice if owed none, and the queue picks again.
// Interrupts off across the switch, as they were found after.
void runQueueYield(struct RunQueue *queue);

// The running thread ends; the next one, or the idle thread, frees it.
[[noreturn]] void runQueueExit(struct RunQueue *queue);

// The slice's timer fired, from its interrupt (Linux's hrtick): the running thread's time counted, a switch asked
// for, made on the interrupt's return.
void runQueueSliceExpired(struct RunQueue *queue);

// Linux's preempt_schedule, for arch/preempt.h's preemptSchedule: switches while a reschedule is wanted, if nothing
// holds preemption off and interrupts are on; else the switch waits for the next chance.
void runQueuePreempt(struct RunQueue *queue);

// Linux's preempt_schedule_irq, for arch/preempt.h's preemptScheduleIrq: an interrupt returning, interrupts off.
void runQueuePreemptIrq(struct RunQueue *queue);

// Whether only the idle thread is left: none queued, none running but it.
bool runQueueOnlyIdle(const struct RunQueue *queue);
