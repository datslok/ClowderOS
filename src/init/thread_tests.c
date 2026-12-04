// The boot's thread tests (init/thread_tests.h).
#include "init/thread_tests.h"

#include "arch/preempt.h"
#include "arch/spinlock.h"
#include "log/log.h"
#include "log/panic.h"
#include "sched/kernel_sched.h"
#include "time/kernel_clock.h"
#include "time/kernel_timer.h"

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
    // Each its turns, in whatever order EEVDF chose: on the real clock a thread that ran past its share keeps its
    // deadline when it yields (only one owed time forfeits), so the order is not round-robin. The unit tests check
    // the order with the clock stopped.
    unsigned turnsEach[TURN_THREADS + 1] = {};
    for (unsigned index = 0; index < turnCount; index++) {
        turnsEach[turnOrder[index]]++;
    }
    for (unsigned tag = 1; tag <= TURN_THREADS; tag++) {
        if (turnsEach[tag] != TURNS) {
            panic("test-threads: thread %u took %u turns, not %u", tag, turnsEach[tag], TURNS);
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
    logInfo("test-threads: %u threads, %u turns each, exited, freed; %u of %u stacks cached", TURN_THREADS, TURNS,
            reused, TURN_THREADS);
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

static constexpr unsigned SPINNERS = 2;
static constexpr uint64_t SPIN_NS = 50'000'000;
// The slices the first spinner holds a lock across.
static constexpr uint64_t HELD_SLICES = 3;
// Turns each spinner must get in SPIN_NS: tens are due, as slices are 1.4-2.8 ms.
static constexpr unsigned SPINNER_TURNS_LEAST = 3;

static uint64_t spinEnd;
static struct SpinLock heldLock;
static volatile unsigned lastSpinner = SPINNERS;
static volatile unsigned turnsOf[SPINNERS];
static unsigned otherTurnsWhileHeld;

static void noteTurn(unsigned index) {
    if (lastSpinner != index) {
        lastSpinner = index;
        turnsOf[index] = turnsOf[index] + 1;
    }
}

static void spinUntil(unsigned index, uint64_t end) {
    while (clockNow() < end) {
        noteTurn(index);
    }
}

// Never yields. The first holds a spinlock across several slices before spinning free: the other may not run then.
static void spinner(void *argument) {
    unsigned index = (unsigned)(uintptr_t)argument;
    noteTurn(index);
    if (index == 0) {
        spinLock(&heldLock);
        unsigned before = turnsOf[1];
        spinUntil(index, clockNow() + HELD_SLICES * schedBaseSlice());
        otherTurnsWhileHeld = turnsOf[1] - before;
        spinUnlock(&heldLock);
    }
    spinUntil(index, spinEnd);
}

// A timer event's handler, run while the spinners do: it must count as an interrupt, so nothing in it switches.
static struct TimerEvent probe;
static volatile int probeInInterrupt = -1;

static void probeExpire(struct TimerEvent *, uint64_t) {
    probeInInterrupt = inInterrupt();
}

void threadTestPreempt(void) {
    spinEnd = clockNow() + SPIN_NS;
    probe = (struct TimerEvent){.expire = probeExpire};
    timerArm(&probe, clockNow() + SPIN_NS / 2);
    for (unsigned index = 0; index < SPINNERS; index++) {
        struct Thread *thread = threadCreate(spinner, (void *)(uintptr_t)index, "test-spin");
        if (thread == nullptr) {
            panic("test-preempt: no memory for a thread");
        }
        threadWake(thread);
    }
    // Back only once both exited: the idle thread runs when nothing else is queued.
    threadYield();
    if (!schedOnlyIdle()) {
        panic("test-preempt: the idle thread ran while spinners were queued");
    }
    if (turnsOf[0] < SPINNER_TURNS_LEAST || turnsOf[1] < SPINNER_TURNS_LEAST) {
        panic("test-preempt: turns %u and %u, %u each wanted", turnsOf[0], turnsOf[1], SPINNER_TURNS_LEAST);
    }
    if (otherTurnsWhileHeld != 0) {
        panic("test-preempt: the other spinner ran %u times while a spinlock was held", otherTurnsWhileHeld);
    }
    if (schedSliceArmed()) {
        panic("test-preempt: the slice's timer still armed with no thread left");
    }
    logInfo("test-preempt: %u threads never yielding took %u and %u turns in %llu ms of %llu us slices", SPINNERS,
            turnsOf[0], turnsOf[1], (unsigned long long)(SPIN_NS / 1'000'000),
            (unsigned long long)(schedBaseSlice() / 1000));
    if (probeInInterrupt != 1) {
        panic("test-preempt: a timer's handler %s", probeInInterrupt < 0 ? "never ran" : "not counted in_interrupt");
    }
    logInfo("test-preempt: none while a spinlock was held; the slice's timer disarmed after");
}
