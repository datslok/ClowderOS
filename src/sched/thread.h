// Kernel threads on one core and the switch between them (docs/research/SCHEDULER.md): a thread is its own kernel
// stack plus this struct, and a core's run queue holds the threads ready to run. Ready threads take turns in the
// order they became ready, until EEVDF's queue (the roadmap's next stage) chooses instead. Pure: memory comes through
// the caller's functions, so the Windows tests run real threads on heap stacks.
#pragma once

#include "lib/list.h"
#include "mm/layout.h"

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

enum ThreadState {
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
    struct ListNode runNode;
    struct RunQueue *queue;
    ThreadFunction *function;
    void *argument;
    char name[THREAD_NAME_SIZE];
};

// Where threads and stacks come from, and what the queue reports.
struct ThreadMemory {
    // KERNEL_STACK_SIZE bytes, zeroed; nullptr when memory runs out.
    void *(*allocateStack)(void *context);
    void (*freeStack)(void *context, void *stack);
    // A zeroed thread; nullptr when memory runs out.
    struct Thread *(*allocateThread)(void *context);
    void (*freeThread)(void *context, struct Thread *thread);
    // A thread's stack end found overwritten as it switched away: the kernel panics.
    void (*stackCorrupted)(void *context, struct Thread *thread);
    // The thread now running, once on its stack, so the kernel watches that stack's guard page.
    void (*running)(void *context, struct Thread *thread);
    void *context;
};

struct RunQueue {
    struct ListNode ready;
    struct Thread *current;
    // Runs when nothing else is ready; never on the ready list.
    struct Thread *idle;
    // An exited thread, freed by the next one once nothing runs on its stack, as Linux's finish_task_switch.
    struct Thread *dead;
    void *cachedStacks[STACK_CACHE_SIZE];
    size_t cachedCount;
    struct ThreadMemory memory;
};

// The context already running (a core's boot stack, with stack its lowest byte) as a thread: the core's idle thread.
void threadAdopt(struct Thread *thread, const char *name, void *stack);

// A core's queue, idle (adopted) running.
void runQueueInit(struct RunQueue *queue, struct Thread *idle, struct ThreadMemory memory);

// A thread that will run function(argument) on queue once added, then exit; nullptr when memory runs out, with
// nothing kept. name is truncated to THREAD_NAME_SIZE - 1 characters.
struct Thread *threadMake(struct RunQueue *queue, ThreadFunction *function, void *argument, const char *name);

// Ready, after those ready already.
void runQueueAdd(struct RunQueue *queue, struct Thread *thread);

// The running thread goes behind the ready ones (the idle thread nowhere) and the first ready runs; nothing changes
// when none is. Interrupts off across the switch, as they were found after.
void runQueueYield(struct RunQueue *queue);

// The running thread ends; the next ready one, or the idle thread, frees it.
[[noreturn]] void runQueueExit(struct RunQueue *queue);

// Whether only the idle thread is left: none ready, none running but it.
bool runQueueOnlyIdle(const struct RunQueue *queue);
