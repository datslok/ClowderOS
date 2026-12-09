// A core for the scheduler's tests (sched/thread.h): its run queue, its idle thread (the Windows thread that starts
// it), and the hooks behind the queue: heap stacks and threads, each allocation and free counted, one failure planted
// on demand; the clock; the slice's timer; the kick from other cores; what the queue reported. Each Windows thread
// standing in for a core uses its own (fakeCoreStart), and runQueueThisCore answers with it.
#pragma once

#include "sched/thread.h"

#include <stdint.h>

struct FakeCore {
    struct RunQueue queue;
    struct Thread idle;
    alignas(16) uint8_t idleStack[64];
    unsigned stacksMade;
    unsigned stacksFreed;
    unsigned threadsMade;
    unsigned threadsFreed;
    // Threads that began their exit, and the last.
    unsigned exits;
    struct Thread *exitingLast;
    bool failStack;
    bool failThread;
    struct Thread *corrupted;
    // The thread whose reference count was last reported misused, and how.
    struct Thread *brokenReference;
    const char *brokenProblem;
    struct Thread *atomicThread;
    uint64_t atomicCount;
    struct Thread *runningLast;
    unsigned runningCount;
    // Address spaces loaded (CR3 written), and the last.
    struct AddressSpace *spaceLoadedLast;
    unsigned spaceLoads;
    // The kernel's own tables loaded, a space left, and the root they were at.
    unsigned kernelLoads;
    uint64_t kernelRootLoaded;
    // Threads whose vector registers a switch saved, and the last.
    struct Thread *fpuSavedLast;
    unsigned fpuSaves;
    // Threads whose segment registers a switch saved or loaded, and the last of each.
    struct Thread *segmentsSavedLast;
    unsigned segmentSaves;
    struct Thread *segmentsLoadedLast;
    unsigned segmentLoads;
    // Branch guesses dropped; a thread's wishes applied, and the last.
    unsigned guessDrops;
    unsigned wishesApplied;
    struct SpeculationWishes wishesLast;
    uint64_t nowNs;
    unsigned arms;
    unsigned disarms;
    // Kicks sent to this core and not yet taken (fakeCoreTakeKick), and all sent.
    uint32_t kicksPending;
    uint32_t kicksSent;
};

// core's queue started, the calling Windows thread its idle thread: this thread's core from now on, its interrupts on
// and preemption count fresh, the clock at nowNs.
void fakeCoreStart(struct FakeCore *core, uint64_t baseSlice, uint64_t nowNs);

// The core the calling Windows thread stands in for.
struct FakeCore *fakeCoreHere(void);

// queue as this Windows thread's core (runQueueThisCore) instead of its FakeCore's, for tests of bare queues without
// a FakeCore; nullptr goes back to the FakeCore.
void fakeCoreUseQueue(struct RunQueue *queue);

// The kick's interrupt on this thread's core, if one is pending, in the kernel's order (irq/exceptions.c): in a hard
// interrupt, runQueueKicked, out again, the switch if due on the return. True when one was.
bool fakeCoreTakeKick(void);

// The slice timer's interrupt on this thread's core, the same way.
void fakeCoreTimerInterrupt(void);
