// The kernel's threads (sched/thread.h) on each core's own run queue: stacks from vmalloc with their guard page,
// threads from kmalloc, the running thread's stack watched for guard hits. Kernel glue, not built into the Windows
// tests. A thread stays on the core that woke it, until the scheduler's stage of several cores (ROADMAP.md).
#pragma once

#include "sched/thread.h"

// This core's context, on its boot or start stack, adopted as its idle thread, Linux's "swapper/N". Once vmalloc and
// kmalloc run and the stack is watched (irq/exceptions.h): its bounds come from there.
void schedStartCore(void);

// The thread running on this core, Linux's current.
struct Thread *currentThread(void);

// A thread that will run function(argument), then exit; nullptr when memory runs out. Not run until threadWake, as
// Linux's kthread_create.
struct Thread *threadCreate(ThreadFunction *function, void *argument, const char *name);

// Ready on this core, behind those ready already.
void threadWake(struct Thread *thread);

// The running thread steps aside for the next ready one on this core.
void threadYield(void);

// The running thread ends, as a thread function returning does.
[[noreturn]] void threadExit(void);

// Whether this core runs only its idle thread, none ready.
bool schedOnlyIdle(void);

// This core's EEVDF base slice, and whether its slice timer is armed: for the boot's checks.
uint64_t schedBaseSlice(void);
bool schedSliceArmed(void);
