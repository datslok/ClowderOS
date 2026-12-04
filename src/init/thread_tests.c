// The boot's thread tests (init/thread_tests.h).
#include "init/thread_tests.h"

#include "log/log.h"
#include "log/panic.h"
#include "sched/kernel_sched.h"

#include <stdint.h>

static constexpr unsigned TURN_THREADS = 3;
static constexpr unsigned TURNS = 3;
// Yields of the idle thread before the test gives up on the others ending.
static constexpr unsigned IDLE_YIELDS_MOST = 100;

static unsigned turnOrder[TURN_THREADS * TURNS];
static unsigned turnCount;

static void takeTurns(void *argument) {
    unsigned tag = (unsigned)(uintptr_t)argument;
    for (unsigned turn = 0; turn < TURNS; turn++) {
        if (turnCount < TURN_THREADS * TURNS) {
            turnOrder[turnCount++] = tag;
        }
        threadYield();
    }
}

// TURN_THREADS threads taking turns, their stacks in stacks; the idle thread yields until they have exited.
static void runTurns(void **stacks) {
    turnCount = 0;
    for (unsigned index = 0; index < TURN_THREADS; index++) {
        struct Thread *thread = threadCreate(takeTurns, (void *)(uintptr_t)(index + 1), "test-turns");
        if (thread == nullptr) {
            panic("test-threads: no memory for a thread");
        }
        stacks[index] = thread->stack;
        threadWake(thread);
    }
    for (unsigned yields = 0; yields < IDLE_YIELDS_MOST && !schedOnlyIdle(); yields++) {
        threadYield();
    }
    if (!schedOnlyIdle()) {
        panic("test-threads: the threads never all exited");
    }
}

void threadTestTurns(void) {
    void *first[TURN_THREADS];
    runTurns(first);
    if (turnCount != TURN_THREADS * TURNS) {
        panic("test-threads: %u turns taken, %u wanted", turnCount, TURN_THREADS * TURNS);
    }
    for (unsigned index = 0; index < turnCount; index++) {
        if (turnOrder[index] != index % TURN_THREADS + 1) {
            panic("test-threads: turn %u went to thread %u, not %u", index, turnOrder[index], index % TURN_THREADS + 1);
        }
    }
    void *second[TURN_THREADS];
    runTurns(second);
    unsigned reused = 0;
    for (unsigned index = 0; index < TURN_THREADS; index++) {
        for (unsigned before = 0; before < TURN_THREADS; before++) {
            reused += second[index] == first[before];
        }
    }
    if (reused != STACK_CACHE_SIZE) {
        panic("test-threads: %u stacks reused from the cache, %zu wanted", reused, STACK_CACHE_SIZE);
    }
    logInfo("test-threads: %u threads, %u turns each in order, exited, freed; %u of %u stacks cached", TURN_THREADS,
            TURNS, reused, TURN_THREADS);
}

[[gnu::noinline]] static void panicInThread(void *) {
    panic("test-thread-panic in %s", currentThread()->name);
}

// The thread runs at the idle thread's yield and never comes back.
static void runAlone(ThreadFunction *function, const char *name) {
    struct Thread *thread = threadCreate(function, nullptr, name);
    if (thread == nullptr) {
        panic("%s: no memory for a thread", name);
    }
    threadWake(thread);
    threadYield();
    panic("%s: the thread came back", name);
}

void threadTestPanic(void) {
    runAlone(panicInThread, "test-panic");
}

// Volatile, so the compiler cannot see the recursion never ends and turn it into a loop or a trap.
static volatile unsigned overflowDepthMost = UINT32_MAX;

[[gnu::noinline]] static unsigned overflowThreadStack(unsigned depth) {
    volatile unsigned char room[256];
    room[0] = (unsigned char)depth;
    if (depth == overflowDepthMost) {
        return room[0];
    }
    return overflowThreadStack(depth + 1) + room[0];
}

static void overflowInThread(void *) {
    overflowThreadStack(0);
}

void threadTestOverflow(void) {
    runAlone(overflowInThread, "test-overflow");
}
