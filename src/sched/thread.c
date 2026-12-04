// Kernel threads on one core (sched/thread.h).
#include "sched/thread.h"

#include "arch/interrupt_flag.h"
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

void threadAdopt(struct Thread *thread, const char *name, void *stack) {
    *thread = (struct Thread){.stack = stack, .state = THREAD_RUNNING};
    listInit(&thread->runNode);
    copyName(thread, name);
    markStackEnd(stack);
}

void runQueueInit(struct RunQueue *queue, struct Thread *idle, struct ThreadMemory memory) {
    *queue = (struct RunQueue){.current = idle, .idle = idle, .memory = memory};
    listInit(&queue->ready);
    idle->queue = queue;
}

// A stack from the cache, cleared as Linux clears a reused one, else a new one.
static void *takeStack(struct RunQueue *queue) {
    if (queue->cachedCount == 0) {
        return queue->memory.allocateStack(queue->memory.context);
    }
    void *stack = queue->cachedStacks[--queue->cachedCount];
    memset(stack, 0, KERNEL_STACK_SIZE);
    return stack;
}

static void giveStack(struct RunQueue *queue, void *stack) {
    if (queue->cachedCount < STACK_CACHE_SIZE) {
        queue->cachedStacks[queue->cachedCount++] = stack;
        return;
    }
    queue->memory.freeStack(queue->memory.context, stack);
}

[[noreturn, gnu::sysv_abi]] static void threadStart(void *from, void *argument);

struct Thread *threadMake(struct RunQueue *queue, ThreadFunction *function, void *argument, const char *name) {
    void *stack = takeStack(queue);
    if (stack == nullptr) {
        return nullptr;
    }
    struct Thread *thread = queue->memory.allocateThread(queue->memory.context);
    if (thread == nullptr) {
        giveStack(queue, stack);
        return nullptr;
    }
    *thread = (struct Thread){
        .stack = stack,
        .state = THREAD_READY,
        .queue = queue,
        .function = function,
        .argument = argument,
    };
    listInit(&thread->runNode);
    copyName(thread, name);
    markStackEnd(stack);
    thread->stackPointer = archSwitchFrameInit((uintptr_t)stack + KERNEL_STACK_SIZE, threadStart, thread);
    return thread;
}

void runQueueAdd(struct RunQueue *queue, struct Thread *thread) {
    uint64_t flags = cpuInterruptsSave();
    thread->state = THREAD_READY;
    thread->queue = queue;
    listAddTail(&queue->ready, &thread->runNode);
    cpuInterruptsRestore(flags);
}

bool runQueueOnlyIdle(const struct RunQueue *queue) {
    return listEmpty(&queue->ready) && queue->current == queue->idle;
}

static struct Thread *takeNext(struct RunQueue *queue) {
    struct ListNode *node = listFirst(&queue->ready);
    if (node == nullptr) {
        return queue->idle;
    }
    listRemove(node);
    return LIST_ENTRY(node, struct Thread, runNode);
}

// Once on the next thread's stack: its stack watched, and the thread that exited is off its own, so its stack and
// struct can go.
static void finishSwitch(struct RunQueue *queue) {
    queue->memory.running(queue->memory.context, queue->current);
    struct Thread *dead = queue->dead;
    if (dead == nullptr) {
        return;
    }
    queue->dead = nullptr;
    giveStack(queue, dead->stack);
    queue->memory.freeThread(queue->memory.context, dead);
}

// Interrupts off. Linux's schedule_debug checks the stack end of the thread leaving.
static void switchTo(struct RunQueue *queue, struct Thread *next) {
    struct Thread *previous = queue->current;
    if (*(const uint64_t *)previous->stack != STACK_END_MAGIC) {
        queue->memory.stackCorrupted(queue->memory.context, previous);
    }
    next->state = THREAD_RUNNING;
    queue->current = next;
    archSwitchStacks(&previous->stackPointer, next->stackPointer, previous);
    finishSwitch(queue);
}

void runQueueYield(struct RunQueue *queue) {
    uint64_t flags = cpuInterruptsSave();
    struct Thread *previous = queue->current;
    if (previous != queue->idle) {
        previous->state = THREAD_READY;
        listAddTail(&queue->ready, &previous->runNode);
    }
    struct Thread *next = takeNext(queue);
    if (next != previous) {
        switchTo(queue, next);
    } else {
        next->state = THREAD_RUNNING;
    }
    cpuInterruptsRestore(flags);
}

void runQueueExit(struct RunQueue *queue) {
    cpuInterruptsOff();
    struct Thread *previous = queue->current;
    previous->state = THREAD_DEAD;
    queue->dead = previous;
    switchTo(queue, takeNext(queue));
    __builtin_unreachable();
}

// A new thread's first code on its own stack, interrupts off as the switch left them.
[[noreturn, gnu::sysv_abi]] static void threadStart(void *, void *argument) {
    struct Thread *thread = argument;
    finishSwitch(thread->queue);
    cpuInterruptsOn();
    thread->function(thread->argument);
    runQueueExit(thread->queue);
}
