// Kernel threads on one core and the scheduler choosing among them (sched/thread.h); each function names the Linux
// one it follows, from kernel/sched/core.c and fair.c.
#include "sched/thread.h"

#include "arch/interrupt_flag.h"
#include "arch/preempt.h"
#include "arch/switch.h"
#include "lib/memory.h"

static void copyName(struct Thread *thread, const char *name) {
    size_t length = 0;
    while (length < THREAD_NAME_SIZE - 1 && name[length] != '\0') {
        thread->name[length] = name[length];
        length++;
    }
    thread->name[length] = '\0';
}

static void markStackEnd(void *stack) {
    *(uint64_t *)stack = STACK_END_MAGIC;
}

static struct Thread *threadOf(struct FairEntity *entity) {
    return (struct Thread *)((char *)entity - offsetof(struct Thread, fair));
}

static uint64_t timeNow(const struct RunQueue *queue) {
    return queue->hooks.now(queue->hooks.context);
}

void threadAdopt(struct Thread *thread, const char *name, void *stack) {
    *thread = (struct Thread){.stack = stack, .state = THREAD_RUNNING};
    copyName(thread, name);
    markStackEnd(stack);
}

void runQueueInit(struct RunQueue *queue, struct Thread *idle, struct RunQueueHooks hooks, uint64_t baseSlice) {
    *queue = (struct RunQueue){.current = idle, .idle = idle, .hooks = hooks};
    fairQueueInit(&queue->fair, baseSlice);
    idle->queue = queue;
}

// A stack from the cache, cleared as Linux clears a reused one, else a new one. The cache is the core's: preemption
// held off, so no other thread on it takes the same slot.
static void *takeStack(struct RunQueue *queue) {
    preemptDisable();
    void *stack = queue->cachedCount != 0 ? queue->cachedStacks[--queue->cachedCount] : nullptr;
    preemptEnable();
    if (stack == nullptr) {
        return queue->hooks.allocateStack(queue->hooks.context);
    }
    memset(stack, 0, KERNEL_STACK_SIZE);
    return stack;
}

static void giveStack(struct RunQueue *queue, void *stack) {
    preemptDisable();
    bool cached = queue->cachedCount < STACK_CACHE_SIZE;
    if (cached) {
        queue->cachedStacks[queue->cachedCount++] = stack;
    }
    preemptEnable();
    if (!cached) {
        queue->hooks.freeStack(queue->hooks.context, stack);
    }
}

[[noreturn, gnu::sysv_abi]] static void threadStart(void *from, void *argument);

struct Thread *threadMake(struct RunQueue *queue, ThreadFunction *function, void *argument, const char *name) {
    void *stack = takeStack(queue);
    if (stack == nullptr) {
        return nullptr;
    }
    struct Thread *thread = queue->hooks.allocateThread(queue->hooks.context);
    if (thread == nullptr) {
        giveStack(queue, stack);
        return nullptr;
    }
    *thread = (struct Thread){
        .stack = stack,
        .state = THREAD_NEW,
        .queue = queue,
        .function = function,
        .argument = argument,
    };
    fairEntityInit(&thread->fair, 0);
    copyName(thread, name);
    markStackEnd(stack);
    thread->stackPointer = archSwitchFrameInit((uintptr_t)stack + KERNEL_STACK_SIZE, threadStart, thread);
    return thread;
}

// Linux's hrtick_start_fair, the lock held: the running thread's timer for when its v reaches its deadline, only
// while another thread waits. Unlike Linux's, disarmed as soon as none does, so a core left with one thread takes no
// interrupt at all.
static void setSliceTimer(struct RunQueue *queue, uint64_t now) {
    struct Thread *current = queue->current;
    if (current == queue->idle || queue->fair.queued <= 1) {
        if (queue->sliceArmed) {
            queue->hooks.disarmSlice(queue->hooks.context);
            queue->sliceArmed = false;
        }
        return;
    }
    const struct FairEntity *entity = &current->fair;
    int64_t ahead = (int64_t)(entity->deadline - entity->vruntime);
    if (ahead < 0) {
        setNeedResched();
        return;
    }
    // Virtual time back to real: x weight / 1024. Below 2^37 x 2^17, as a slice is at most 100 ms.
    uint64_t delay = (uint64_t)ahead * entity->weight / NICE_0_WEIGHT;
    delay = delay > SLICE_TIMER_MIN_NS ? delay : SLICE_TIMER_MIN_NS;
    uint64_t deadline = now + delay;
    uint64_t moved =
        deadline > queue->sliceDeadline ? deadline - queue->sliceDeadline : queue->sliceDeadline - deadline;
    if (queue->sliceArmed && moved <= SLICE_TIMER_SLACK_NS) {
        return;
    }
    queue->hooks.armSlice(queue->hooks.context, deadline);
    queue->sliceArmed = true;
    queue->sliceDeadline = deadline;
}

// Linux's wake_up_new_task and wakeup_preempt: the idle class gives way to any thread; a running thread now shares
// the core, so its slice is timed (hrtick_update).
void runQueueAdd(struct RunQueue *queue, struct Thread *thread) {
    uint64_t flags = spinLockIrqSave(&queue->lock);
    uint64_t now = timeNow(queue);
    bool isNew = thread->state == THREAD_NEW;
    thread->state = THREAD_READY;
    thread->queue = queue;
    fairEnqueue(&queue->fair, &thread->fair, isNew, now);
    if (queue->current == queue->idle) {
        setNeedResched();
    } else if (!queue->sliceArmed) {
        setSliceTimer(queue, now);
    }
    spinUnlockIrqRestore(&queue->lock, flags);
}

bool runQueueOnlyIdle(const struct RunQueue *queue) {
    return queue->fair.queued == 0 && queue->current == queue->idle;
}

// Linux's pick_next_task and put_prev_set_next_task: the fair class's choice, else the idle thread. A thread picked
// again stays as it is, as Linux's same-task repick.
static struct Thread *pickNext(struct RunQueue *queue, uint64_t now) {
    struct Thread *previous = queue->current;
    struct FairEntity *picked = fairPick(&queue->fair, now);
    struct Thread *next = picked != nullptr ? threadOf(picked) : queue->idle;
    if (next == previous) {
        return next;
    }
    if (previous != queue->idle) {
        fairPutPrevious(&queue->fair, now);
        if (previous->state == THREAD_RUNNING) {
            previous->state = THREAD_READY;
        }
    }
    if (next != queue->idle) {
        fairSetNext(&queue->fair, &next->fair, now);
    }
    next->state = THREAD_RUNNING;
    queue->current = next;
    return next;
}

// Once on the next thread's stack, the lock still held: its stack watched, and the thread that exited taken, freed
// by freeDead once the lock is let go.
static struct Thread *finishSwitch(struct RunQueue *queue) {
    queue->hooks.running(queue->hooks.context, queue->current);
    struct Thread *dead = queue->dead;
    queue->dead = nullptr;
    return dead;
}

// Linux's finish_task_switch's put_task_stack, after the lock.
static void freeDead(struct RunQueue *queue, struct Thread *dead) {
    if (dead == nullptr) {
        return;
    }
    giveStack(queue, dead->stack);
    queue->hooks.freeThread(queue->hooks.context, dead);
}

// Linux's context_switch, the lock held and interrupts off; schedule_debug checks the stack end of the thread
// leaving. Returns, on this thread's stack once it runs again, the thread that exited before.
static struct Thread *switchTo(struct RunQueue *queue, struct Thread *previous, struct Thread *next) {
    if (*(const uint64_t *)previous->stack != STACK_END_MAGIC) {
        queue->hooks.stackCorrupted(queue->hooks.context, previous);
    }
    archSwitchStacks(&previous->stackPointer, next->stackPointer, previous);
    return finishSwitch(queue);
}

// Linux's __schedule, preemption held off once by the caller: the running thread's time counted, an exited one taken
// off the queue, the next picked and its slice timed. Interrupts off across the switch and restored after, each
// thread its own: the boot core's start runs as its idle thread with interrupts off, which Linux's (a thread of its
// own) never does.
static void schedule(struct RunQueue *queue) {
    uint64_t count = preemptCountValue();
    if (count != PREEMPT_OFFSET) {
        queue->hooks.schedulingWhileAtomic(queue->hooks.context, queue->current, count);
    }
    uint64_t flags = spinLockIrqSave(&queue->lock);
    uint64_t now = timeNow(queue);
    struct Thread *previous = queue->current;
    if (previous->state == THREAD_DEAD) {
        // Linux's DEQUEUE_SPECIAL: an exiting thread is never kept queued owing time; taken off as a move, its kept
        // deadline never read.
        fairDequeue(&queue->fair, &previous->fair, false, now);
        queue->dead = previous;
    }
    struct Thread *next = pickNext(queue, now);
    clearNeedResched();
    setSliceTimer(queue, now);
    struct Thread *dead = next != previous ? switchTo(queue, previous, next) : nullptr;
    spinUnlockIrqRestore(&queue->lock, flags);
    freeDead(queue, dead);
}

// Linux's schedule: again while a reschedule is still wanted.
static void scheduleWhileWanted(struct RunQueue *queue) {
    do {
        preemptDisable();
        schedule(queue);
        preemptEnableNoResched();
    } while (needResched());
}

// Linux's do_sched_yield.
void runQueueYield(struct RunQueue *queue) {
    uint64_t flags = spinLockIrqSave(&queue->lock);
    if (queue->current != queue->idle) {
        fairYield(&queue->fair, timeNow(queue));
    }
    preemptDisable();
    spinUnlockIrqRestore(&queue->lock, flags);
    preemptEnableNoResched();
    scheduleWhileWanted(queue);
}

// Linux's do_task_dead.
void runQueueExit(struct RunQueue *queue) {
    preemptDisable();
    queue->current->state = THREAD_DEAD;
    schedule(queue);
    __builtin_unreachable();
}

// Linux's hrtick and its queued task_tick: the timer was set for the slice's end, so the switch is asked for without
// checking further.
void runQueueSliceExpired(struct RunQueue *queue) {
    spinLock(&queue->lock);
    queue->sliceArmed = false;
    if (queue->current != queue->idle) {
        fairUpdateCurrent(&queue->fair, timeNow(queue));
        setNeedResched();
    }
    spinUnlock(&queue->lock);
}

// Linux's preemptible(): nothing holding preemption off, interrupts on.
void runQueuePreempt(struct RunQueue *queue) {
    if (preemptCountValue() != 0 || !cpuInterruptsEnabled()) {
        return;
    }
    scheduleWhileWanted(queue);
}

void runQueuePreemptIrq(struct RunQueue *queue) {
    scheduleWhileWanted(queue);
}

// A new thread's first code on its own stack, Linux's schedule_tail: the lock and interrupts as the switch left them,
// preemption held off twice (PREEMPT_SWITCH_COUNT); let go in Linux's order.
[[noreturn, gnu::sysv_abi]] static void threadStart(void *, void *argument) {
    struct Thread *thread = argument;
    struct RunQueue *queue = thread->queue;
    struct Thread *dead = finishSwitch(queue);
    spinUnlock(&queue->lock);
    cpuInterruptsOn();
    freeDead(queue, dead);
    preemptEnable();
    thread->function(thread->argument);
    runQueueExit(queue);
}
