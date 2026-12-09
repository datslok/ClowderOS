// The boot's thread tests (init/thread_tests.h).
#include "init/thread_tests.h"

#include "arch/cpu.h"
#include "arch/idle.h"
#include "arch/interrupt_flag.h"
#include "arch/paging.h"
#include "arch/per_core.h"
#include "arch/preempt.h"
#include "arch/spinlock.h"
#include "arch/user_access.h"
#include "init/memory.h"
#include "init/test_wait.h"
#include "lib/bitmap.h"
#include "lib/errno.h"
#include "log/log.h"
#include "log/panic.h"
#include "sched/kernel_sched.h"
#include "sched/stress.h"
#include "sched/wait.h"
#include "smp/kernel_stop.h"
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

// TURN_THREADS threads taking turns, their stacks in stacks; the idle thread yields until they have exited. Bound to
// this core: the turns and the stack cache are one core's, and an idle core kicked would take a thread (sched/nohz.h).
static void runTurns(void **stacks) {
    turnCount = 0;
    for (unsigned index = 0; index < TURN_THREADS; index++) {
        struct Thread *thread =
            threadCreateOn(thisCoreNumber(), takeTurns, (void *)(uintptr_t)(index + 1), "test-turns");
        if (thread == nullptr) {
            panic("test-threads: no memory for a thread");
        }
        stacks[index] = thread->stack;
        threadWakeNew(thread);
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
    threadWakeNew(thread);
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
// The turns each spinner must get. SPIN_NS gives tens, as slices are 1.4-2.8 ms, unless the host starves QEMU, whose
// clock goes on meanwhile: then they spin on until both have them and the probe ran, TEST_WAIT_NS in all.
static constexpr unsigned SPINNER_TURNS_LEAST = 3;

static uint64_t spinStart;
static struct SpinLock heldLock;
static volatile unsigned lastSpinner = SPINNERS;
static volatile unsigned turnsOf[SPINNERS];
static unsigned otherTurnsWhileHeld;
// What in_interrupt said in the probe's handler, -1 until it ran.
static volatile int probeInInterrupt = -1;

static void noteTurn(unsigned index) {
    if (lastSpinner != index) {
        lastSpinner = index;
        turnsOf[index] = turnsOf[index] + 1;
    }
}

static bool turnsTaken(void) {
    return turnsOf[0] >= SPINNER_TURNS_LEAST && turnsOf[1] >= SPINNER_TURNS_LEAST;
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
    spinUntil(index, spinStart + SPIN_NS);
    while ((!turnsTaken() || probeInInterrupt < 0) && clockNow() < spinStart + TEST_WAIT_NS) {
        noteTurn(index);
    }
}

// A timer event's handler, run while the spinners do: it must count as an interrupt, so nothing in it switches.
static struct TimerEvent probe;

static void probeExpire(struct TimerEvent *, uint64_t) {
    probeInInterrupt = inInterrupt();
}

void threadTestPreempt(void) {
    spinStart = clockNow();
    probe = (struct TimerEvent){.expire = probeExpire};
    timerArm(&probe, clockNow() + SPIN_NS / 2);
    // Bound to this core: the test is of preemption on one core, and an idle core kicked would take a spinner.
    for (unsigned index = 0; index < SPINNERS; index++) {
        struct Thread *thread = threadCreateOn(thisCoreNumber(), spinner, (void *)(uintptr_t)index, "test-spin");
        if (thread == nullptr) {
            panic("test-preempt: no memory for a thread");
        }
        threadWakeNew(thread);
    }
    // Back only once both exited: the idle thread runs when nothing else is queued.
    threadYield();
    uint64_t spunNs = clockNow() - spinStart;
    if (!schedOnlyIdle()) {
        panic("test-preempt: the idle thread ran while spinners were queued");
    }
    if (!turnsTaken()) {
        panic("test-preempt: turns %u and %u, %u each wanted", turnsOf[0], turnsOf[1], SPINNER_TURNS_LEAST);
    }
    if (otherTurnsWhileHeld != 0) {
        panic("test-preempt: the other spinner ran %u times while a spinlock was held", otherTurnsWhileHeld);
    }
    if (schedSliceArmed()) {
        panic("test-preempt: the slice's timer still armed with no thread left");
    }
    logInfo("test-preempt: %u threads never yielding took %u and %u turns in %llu ms of %llu us slices", SPINNERS,
            turnsOf[0], turnsOf[1], (unsigned long long)(spunNs / 1'000'000),
            (unsigned long long)(schedBaseSlice() / 1000));
    if (probeInInterrupt != 1) {
        panic("test-preempt: a timer's handler %s", probeInInterrupt < 0 ? "never ran" : "not counted in_interrupt");
    }
    logInfo("test-preempt: none while a spinlock was held; the slice's timer disarmed after");
}

static constexpr unsigned WAKE_CORES = 4;
// The pinger and ponger; then the mover and its holder.
static constexpr unsigned WAKE_THREADS = 4;
static constexpr unsigned ROUNDS = 10'000;
// The spinner's first slice, half its 100 ms as a new thread's (PLACE_DEADLINE_INITIAL). A thread woken to preempt it
// that ran less than this after the spinner was made can only have preempted it: the slice was not over. One that ran
// later proves nothing, as a busy host may stop QEMU meanwhile, so the wake is tried again; a wake that never
// preempts fails every try.
static constexpr uint64_t SPINNER_SLICE_NS = SLICE_MAX_NS / 2;
static constexpr unsigned PREEMPT_TRIES = 100;
// The woken thread's slice: shorter than the spinner's 100 ms, so it preempts (PREEMPT_SHORT), yet long enough for
// its first steps under QEMU's emulation, which took 900 us: at 100 us its slice ran out before it could note that it
// ran, and the spinner, rightly, had the core back to its deadline.
static constexpr uint64_t WOKEN_SLICE_NS = 10'000'000;

static struct WaitQueue pingQueue;
static struct WaitQueue pongQueue;
static struct WaitQueue doneQueue;
static unsigned pinged;
static unsigned ponged;
static unsigned threadsDone;

static void doneOne(void) {
    __atomic_add_fetch(&threadsDone, 1, __ATOMIC_RELEASE);
    wakeUp(&doneQueue);
}

static void pinger(void *) {
    for (unsigned round = 1; round <= ROUNDS; round++) {
        __atomic_store_n(&pinged, round, __ATOMIC_RELEASE);
        wakeUp(&pongQueue);
        waitEvent(&pingQueue, __atomic_load_n(&ponged, __ATOMIC_ACQUIRE) == round);
    }
    doneOne();
}

static void ponger(void *) {
    for (unsigned round = 1; round <= ROUNDS; round++) {
        waitEvent(&pongQueue, __atomic_load_n(&pinged, __ATOMIC_ACQUIRE) == round);
        __atomic_store_n(&ponged, round, __ATOMIC_RELEASE);
        wakeUp(&pingQueue);
    }
    doneOne();
}

static struct WaitQueue shortQueue;
static bool shortWoken;
static bool spinnerRunning;
static uint64_t ranAt;

// Never yields until the short-sliced thread ran.
static void longSpinner(void *) {
    __atomic_store_n(&spinnerRunning, true, __ATOMIC_RELEASE);
    while (__atomic_load_n(&ranAt, __ATOMIC_ACQUIRE) == 0) {
        cpuRelax();
    }
}

static void shortSleeper(void *) {
    waitEvent(&shortQueue, __atomic_load_n(&shortWoken, __ATOMIC_ACQUIRE));
    __atomic_store_n(&ranAt, clockNow(), __ATOMIC_RELEASE);
}

static struct WaitQueue moveQueue;
static bool moveWoken;
static bool holderRunning;
static unsigned movedTo = UINT32_MAX;

// Bound to CPU 3, keeps it busy until the mover woke.
static void holder(void *) {
    __atomic_store_n(&holderRunning, true, __ATOMIC_RELEASE);
    while (__atomic_load_n(&movedTo, __ATOMIC_ACQUIRE) == UINT32_MAX) {
        cpuRelax();
    }
    doneOne();
}

// Free to move, asleep on CPU 3: notes the core it woke on (nothing moves a running thread yet).
static void mover(void *) {
    waitEvent(&moveQueue, __atomic_load_n(&moveWoken, __ATOMIC_ACQUIRE));
    __atomic_store_n(&movedTo, thisCoreNumber(), __ATOMIC_RELEASE);
    doneOne();
}

static struct Thread *startOn(unsigned core, ThreadFunction *function, const char *name, uint64_t slice) {
    struct Thread *thread = threadCreateOn(core, function, nullptr, name);
    if (thread == nullptr) {
        panic("test-wake: no thread on CPU %u", core);
    }
    fairEntitySetSlice(&thread->fair, slice);
    threadWakeNew(thread);
    return thread;
}

// Set as the coordinator ends: the boot core's idle thread cannot tell from its queue alone, as the coordinator
// asleep leaves it idle too.
static bool coordinated;
static volatile bool wakeTestTimedOut;
// The last try: how long after its wake the short-sliced thread ran, and after the spinner was made; the tries.
static uint64_t preemptAfterWakeNs;
static uint64_t preemptAfterMadeNs;
static unsigned preemptTries;

// The coordinator's turn of a wait: its core's idle thread, which ends the other hangs, does not run meanwhile.
static void yieldFor(const char *what) {
    if (wakeTestTimedOut) {
        panic("test-wake: waited in vain for %s", what);
    }
    threadYield();
}

// Until thread is asleep and off its core's stack.
static void waitAsleep(const struct Thread *thread) {
    while (__atomic_load_n(&thread->state, __ATOMIC_ACQUIRE) != THREAD_UNINTERRUPTIBLE ||
           __atomic_load_n(&thread->onCore, __ATOMIC_ACQUIRE)) {
        yieldFor("a thread to sleep on CPU 3");
    }
}

// A thread that said it is done may still be exiting.
static void waitIdleOn(unsigned core) {
    while (!schedIdleOn(core)) {
        yieldFor("a CPU to idle");
    }
}

// The short sleeper asleep on CPU 3, the spinner there, then the wake from here: whether it surely preempted.
static bool tryPreempt(void) {
    __atomic_store_n(&shortWoken, false, __ATOMIC_RELAXED);
    __atomic_store_n(&spinnerRunning, false, __ATOMIC_RELAXED);
    __atomic_store_n(&ranAt, 0, __ATOMIC_RELAXED);
    struct Thread *sleeper = startOn(3, shortSleeper, "test-short", WOKEN_SLICE_NS);
    waitAsleep(sleeper);
    uint64_t made = clockNow();
    startOn(3, longSpinner, "test-long", SLICE_MAX_NS);
    while (!__atomic_load_n(&spinnerRunning, __ATOMIC_ACQUIRE)) {
        yieldFor("the spinner");
    }
    uint64_t woken = clockNow();
    __atomic_store_n(&shortWoken, true, __ATOMIC_RELEASE);
    wakeUp(&shortQueue);
    waitIdleOn(3);
    uint64_t ran = __atomic_load_n(&ranAt, __ATOMIC_ACQUIRE);
    preemptAfterWakeNs = ran - woken;
    preemptAfterMadeNs = ran - made;
    return preemptAfterMadeNs < SPINNER_SLICE_NS;
}

// Placement (sched/place.h), once the others ended and CPUs 1 to 3 idle: a thread free to move asleep on CPU 3 while
// a bound one holds it, woken from here (busy, so only weighed: the previous core keeps it). The scan of the one
// cache from the core after CPU 3 meets this core, busy, then idle CPU 1, Linux's select_idle_cpu.
static void moveFromBusyCore(void) {
    struct Thread *moving = threadCreateOn(3, mover, nullptr, "test-move");
    if (moving == nullptr) {
        panic("test-wake: no thread on CPU 3");
    }
    // As threadCreate's would be on that core.
    moving->pinned = false;
    threadWakeNew(moving);
    waitAsleep(moving);
    startOn(3, holder, "test-hold", SLICE_MAX_NS);
    while (!__atomic_load_n(&holderRunning, __ATOMIC_ACQUIRE)) {
        yieldFor("the holder");
    }
    __atomic_store_n(&moveWoken, true, __ATOMIC_RELEASE);
    wakeUp(&moveQueue);
}

// Core 0's part, a thread of its own so it can sleep: the ping-pong started, the wake that preempts beside it, then the
// placement's part.
static void coordinate(void *) {
    startOn(1, ponger, "test-pong", 0);
    startOn(2, pinger, "test-ping", 0);
    bool preempted = false;
    while (!preempted && preemptTries < PREEMPT_TRIES) {
        preemptTries++;
        preempted = tryPreempt();
    }
    waitEvent(&doneQueue, __atomic_load_n(&threadsDone, __ATOMIC_ACQUIRE) == 2);
    for (unsigned core = 1; core < WAKE_CORES; core++) {
        waitIdleOn(core);
    }
    moveFromBusyCore();
    waitEvent(&doneQueue, __atomic_load_n(&threadsDone, __ATOMIC_ACQUIRE) == WAKE_THREADS);
    __atomic_store_n(&coordinated, true, __ATOMIC_RELEASE);
}

static void wakeTestExpire(struct TimerEvent *, uint64_t) {
    wakeTestTimedOut = true;
}

void threadTestWake(void) {
    if (smpOnlineCount() < WAKE_CORES) {
        panic("test-wake: %u CPUs online, %u wanted", smpOnlineCount(), WAKE_CORES);
    }
    waitQueueInit(&pingQueue);
    waitQueueInit(&pongQueue);
    waitQueueInit(&doneQueue);
    waitQueueInit(&shortQueue);
    waitQueueInit(&moveQueue);
    uint64_t start = clockNow();
    static struct TimerEvent limit = {.expire = wakeTestExpire};
    timerArm(&limit, start + TEST_WAIT_NS);
    struct Thread *coordinator = threadCreate(coordinate, nullptr, "test-wake");
    if (coordinator == nullptr) {
        panic("test-wake: no memory for a thread");
    }
    // The boot core idles with interrupts on, woken by the kicks to its coordinator, until every thread has ended.
    cpuInterruptsOn();
    threadWakeNew(coordinator);
    while (!(__atomic_load_n(&coordinated, __ATOMIC_ACQUIRE) && schedOnlyIdle()) && !wakeTestTimedOut) {
        schedIdle();
        cpuWaitForInterrupt();
    }
    cpuInterruptsOff();
    timerDisarm(&limit);
    uint64_t took = clockNow() - start;
    // Before the timeout's panic too, so a stall shows which core's wakes stopped.
    for (unsigned core = 1; core < WAKE_CORES; core++) {
        struct RunQueueWakes wakes = schedWakes(core);
        logInfo("test-wake: CPU %u's wakes: %llu local, %llu remote, %llu listed", core,
                (unsigned long long)wakes.local, (unsigned long long)wakes.remote, (unsigned long long)wakes.listed);
    }
    if (wakeTestTimedOut) {
        panic("test-wake: %u of %u threads ended in %llu ms; %u rounds played", threadsDone, WAKE_THREADS,
              (unsigned long long)(TEST_WAIT_NS / 1'000'000), ponged);
    }
    logInfo("test-wake: %u round trips between CPUs 1 and 2 in %llu ms, no wake lost", ponged,
            (unsigned long long)(took / 1'000'000));
    if (preemptAfterMadeNs >= SPINNER_SLICE_NS) {
        panic("test-wake: the short-sliced thread never ran within the spinner's slice, in %u tries", preemptTries);
    }
    logInfo("test-wake: a short-sliced thread woken from CPU 0 preempted CPU 3's spinner in %llu us, try %u",
            (unsigned long long)(preemptAfterWakeNs / 1000), preemptTries);
    logInfo("test-wake: a thread free to move, asleep on busy CPU 3, woke on CPU %u", movedTo);
}

static constexpr unsigned SPREAD_THREADS = 4;

// Each spinner's core as last seen; when all first differed, 0 until then; the limit, and how many ended.
static unsigned spreadCore[SPREAD_THREADS];
static uint64_t spreadAt;
static uint64_t spreadEnd;
static unsigned spreadDone;

static bool spreadOut(void) {
    uint64_t seen = 0;
    for (unsigned index = 0; index < SPREAD_THREADS; index++) {
        seen |= 1ull << __atomic_load_n(&spreadCore[index], __ATOMIC_SEQ_CST);
    }
    return seen == (1ull << SPREAD_THREADS) - 1;
}

// Spins until the four were seen on four cores: how fast is the unit tests' (tests/nohz_test.c, tests/balance_test.c),
// as a busy host may stop QEMU meanwhile.
static void spreadSpinner(void *argument) {
    unsigned index = (unsigned)(uintptr_t)argument;
    while (__atomic_load_n(&spreadAt, __ATOMIC_ACQUIRE) == 0 && clockNow() < spreadEnd) {
        preemptDisable();
        unsigned core = thisCoreNumber();
        preemptEnable();
        if (core != __atomic_load_n(&spreadCore[index], __ATOMIC_RELAXED)) {
            // Sequentially consistent, as two moving at once must not each miss the other's move.
            __atomic_store_n(&spreadCore[index], core, __ATOMIC_SEQ_CST);
            if (spreadOut()) {
                __atomic_store_n(&spreadAt, clockNow(), __ATOMIC_RELEASE);
            }
        }
        cpuRelax();
    }
    __atomic_add_fetch(&spreadDone, 1, __ATOMIC_RELEASE);
}

void threadTestBalance(void) {
    if (smpOnlineCount() < SPREAD_THREADS) {
        panic("test-balance: %u CPUs online, %u wanted", smpOnlineCount(), SPREAD_THREADS);
    }
    uint64_t start = clockNow();
    spreadEnd = start + TEST_WAIT_NS;
    struct Thread *spinners[SPREAD_THREADS];
    for (unsigned index = 0; index < SPREAD_THREADS; index++) {
        spinners[index] = threadCreate(spreadSpinner, (void *)(uintptr_t)index, "test-spread");
        if (spinners[index] == nullptr) {
            panic("test-balance: no memory for a thread");
        }
    }
    // The boot core idles, as test-wake's, until the spinners end: its idle loop's part balances when it is kicked.
    // All woken before any runs: the first would preempt this idle thread at once and spin alone, the rest unwoken.
    cpuInterruptsOn();
    preemptDisable();
    for (unsigned index = 0; index < SPREAD_THREADS; index++) {
        threadWakeNew(spinners[index]);
    }
    preemptEnable();
    while (__atomic_load_n(&spreadDone, __ATOMIC_ACQUIRE) < SPREAD_THREADS || !schedOnlyIdle()) {
        schedIdle();
        cpuWaitForInterrupt();
    }
    cpuInterruptsOff();
    if (spreadAt == 0) {
        panic("test-balance: the threads were still on CPUs %u, %u, %u and %u after %llu ms", spreadCore[0],
              spreadCore[1], spreadCore[2], spreadCore[3], (unsigned long long)(TEST_WAIT_NS / 1'000'000));
    }
    logInfo("test-balance: %u threads made on CPU 0 ran on CPUs 0-%u, spread in %llu ms", SPREAD_THREADS,
            SPREAD_THREADS - 1, (unsigned long long)((spreadAt - start) / 1'000'000));
}

// hackbench's size here, the most sched/stress.h takes: 4 groups of 8 senders and 8 receivers, 64 threads, 51200
// messages (hackbench's own: 10 groups of 20 and 20, 100 messages each). 2 groups of 4 took 35 ms under QEMU's TCG.
static constexpr unsigned STRESS_GROUPS = STRESS_GROUPS_MAX;
static constexpr unsigned STRESS_PAIRS = STRESS_PAIRS_MAX;
static constexpr unsigned STRESS_MESSAGES = 200;
static constexpr unsigned STRESS_CORES = 4;

static struct Stress stress;
static struct Thread *stressThreads[STRESS_WORKERS_MAX];
static volatile bool stressTimedOut;

static void stressExpire(struct TimerEvent *, uint64_t) {
    stressTimedOut = true;
}

// Each worker made on this core and free to move, held by a reference (threadGet) until checked: placement and the
// balance spread them, and each exits while others may still be waking it.
static void startStress(void) {
    stressInit(&stress, STRESS_GROUPS, STRESS_PAIRS, STRESS_MESSAGES);
    unsigned count = stressWorkerCount(&stress);
    for (unsigned index = 0; index < count; index++) {
        stressThreads[index] = threadCreate(stressWork, &stress.workers[index], "test-stress");
        if (stressThreads[index] == nullptr) {
            panic("test-wake-stress: no memory for a thread");
        }
        threadGet(stressThreads[index]);
    }
    // All woken before any runs, as test-balance's.
    preemptDisable();
    for (unsigned index = 0; index < count; index++) {
        threadWakeNew(stressThreads[index]);
    }
    preemptEnable();
}

// Set as the coordinator ends: the boot core, halted, is woken only by work of its own, so it waits for a thread on
// itself, as test-wake's (a halt waiting for workers ending elsewhere took ~820 ms longer in half the boots, until
// some other interrupt came).
static bool stressCoordinated;

// CPU 0's part, a thread of its own so it can sleep: the workers started, then slept on until all ended, as
// hackbench's parent waits for its children; each then waited for until dead, as it counts itself done just before it
// exits.
// How long making and waking the workers took, and their run from then until the last ended.
static uint64_t stressMadeNs;
static uint64_t stressRanNs;

static void coordinateStress(void *) {
    uint64_t start = clockNow();
    startStress();
    uint64_t made = clockNow();
    waitEvent(&stress.ended, stressDone(&stress));
    stressMadeNs = made - start;
    stressRanNs = clockNow() - made;
    for (unsigned index = 0; index < stressWorkerCount(&stress); index++) {
        while (__atomic_load_n(&stressThreads[index]->state, __ATOMIC_ACQUIRE) != THREAD_DEAD) {
            threadYield();
        }
    }
    __atomic_store_n(&stressCoordinated, true, __ATOMIC_RELEASE);
}

static void logStressWakes(void) {
    for (unsigned core = 0; core < STRESS_CORES; core++) {
        struct RunQueueWakes wakes = schedWakes(core);
        logInfo("test-wake-stress: CPU %u's wakes: %llu local, %llu remote, %llu listed", core,
                (unsigned long long)wakes.local, (unsigned long long)wakes.remote, (unsigned long long)wakes.listed);
    }
}

void threadTestWakeStress(void) {
    if (smpOnlineCount() < STRESS_CORES) {
        panic("test-wake-stress: %u CPUs online, %u wanted", smpOnlineCount(), STRESS_CORES);
    }
    static struct TimerEvent limit = {.expire = stressExpire};
    timerArm(&limit, clockNow() + TEST_WAIT_NS);
    struct Thread *coordinator = threadCreateOn(thisCoreNumber(), coordinateStress, nullptr, "test-stress");
    if (coordinator == nullptr) {
        panic("test-wake-stress: no memory for a thread");
    }
    cpuInterruptsOn();
    threadWakeNew(coordinator);
    while (!(__atomic_load_n(&stressCoordinated, __ATOMIC_ACQUIRE) && schedOnlyIdle()) && !stressTimedOut) {
        schedIdle();
        cpuWaitForInterrupt();
    }
    cpuInterruptsOff();
    timerDisarm(&limit);
    logStressWakes();
    unsigned count = stressWorkerCount(&stress);
    if (stressTimedOut) {
        panic("test-wake-stress: %u of %u threads ended in %llu ms", __atomic_load_n(&stress.done, __ATOMIC_ACQUIRE),
              count, (unsigned long long)(TEST_WAIT_NS / 1'000'000));
    }
    unsigned wrong = stressWrong(&stress);
    if (wrong != 0) {
        panic("test-wake-stress: %u receivers did not get each message once and in order", wrong);
    }
    if (stress.cores != (1ull << STRESS_CORES) - 1) {
        panic("test-wake-stress: the threads ran only on CPUs 0x%llx", (unsigned long long)stress.cores);
    }
    for (unsigned index = 0; index < count; index++) {
        threadPut(stressThreads[index]);
    }
    logInfo("test-wake-stress: %u threads made and woken on CPU 0 in %llu ms", count,
            (unsigned long long)(stressMadeNs / 1'000'000));
    logInfo("test-wake-stress: they passed %u messages on CPUs 0-%u in %llu ms, each once and in order",
            STRESS_GROUPS * STRESS_PAIRS * STRESS_PAIRS * STRESS_MESSAGES, STRESS_CORES - 1,
            (unsigned long long)(stressRanNs / 1'000'000));
}

// The address Linux's static programs start at.
static constexpr uint64_t SPACES_USER_PAGE = 0x400000;

static uint64_t rootSeen;
static bool onCore1Done;

static void readRoot(void *) {
    __atomic_store_n(&rootSeen, cpuReadCr3() & PAGE_ADDRESS_MASK, __ATOMIC_RELAXED);
    __atomic_store_n(&onCore1Done, true, __ATOMIC_RELEASE);
}

// function run by a thread on CPU 1 in space, or a kernel thread for nullptr; once it ran and its exit is behind it, as
// the next thread there is either this test's next or the idle one.
static void runOnCore1(ThreadFunction *function, struct AddressSpace *space) {
    __atomic_store_n(&onCore1Done, false, __ATOMIC_RELAXED);
    struct Thread *thread = threadCreateOn(1, function, nullptr, "test-spaces");
    if (thread == nullptr) {
        panic("test-spaces: no thread on CPU 1");
    }
    if (space != nullptr) {
        threadSetSpace(thread, space);
    }
    threadWakeNew(thread);
    uint64_t end = clockNow() + TEST_WAIT_NS;
    while (!__atomic_load_n(&onCore1Done, __ATOMIC_ACQUIRE)) {
        if (clockNow() > end) {
            panic("test-spaces: the thread on CPU 1 never ran");
        }
        cpuRelax();
    }
}

// The top-level table CR3 named there.
static uint64_t rootOnCore1(struct AddressSpace *space) {
    runOnCore1(readRoot, space);
    return __atomic_load_n(&rootSeen, __ATOMIC_RELAXED);
}

// A space with one zeroed page for user code, reached through its tables only.
static struct AddressSpace *spaceWithPage(const struct AddressSpaceMemory *memory) {
    struct AddressSpace *space = nullptr;
    if (addressSpaceCreate(memory, &space) != 0 ||
        addressSpaceMapZeroed(space, SPACES_USER_PAGE, PAGE_SIZE, PAGE_WRITE | PAGE_NO_EXECUTE) != 0) {
        panic("test-spaces: no memory for an address space");
    }
    struct PageTranslation translation = {};
    if (pageTableTranslate(memory->tables, space->root, SPACES_USER_PAGE, &translation) != 0 ||
        (translation.flags & PAGE_USER) == 0 ||
        pageTableTranslate(memory->tables, memory->kernelRoot, SPACES_USER_PAGE, &translation) != -EFAULT) {
        panic("test-spaces: the user page is not the space's alone");
    }
    return space;
}

// Each check's root against the one wanted.
static void expectRoot(const char *who, uint64_t seen, uint64_t wanted) {
    if (seen != wanted) {
        panic("test-spaces: %s ran with CR3 %llx, not %llx", who, (unsigned long long)seen, (unsigned long long)wanted);
    }
}

static uint64_t wordSeen;

// Through the program's own address, so through the TLB.
static void readWord(void *) {
    uint64_t word = 0;
    if (copyFromUser(&word, SPACES_USER_PAGE, sizeof(word)) != 0) {
        panic("test-spaces: the user page not read on CPU 1");
    }
    __atomic_store_n(&wordSeen, word, __ATOMIC_RELAXED);
    __atomic_store_n(&onCore1Done, true, __ATOMIC_RELEASE);
}

static void expectWord(struct AddressSpace *space, uint64_t wanted) {
    runOnCore1(readWord, space);
    uint64_t seen = __atomic_load_n(&wordSeen, __ATOMIC_RELAXED);
    if (seen != wanted) {
        panic("test-spaces: CPU 1 read %llu from the user page, not %llu", (unsigned long long)seen,
              (unsigned long long)wanted);
    }
}

static void putWord(struct AddressSpace *space, uint64_t word) {
    if (addressSpaceCopyIn(space, SPACES_USER_PAGE, &word, sizeof(word)) != 0) {
        panic("test-spaces: no word put in the user page");
    }
}

// The first's page replaced by this core while CPU 1, which may keep its TLB entries by PCID, runs the second: back in
// the first it must read the new page. Another page is mapped in between, taking the old one if the allocator hands it
// out again: the new one must be elsewhere for a stale entry to show.
static void pageReplacedAside(struct AddressSpace *first, struct AddressSpace *second) {
    putWord(first, 1);
    putWord(second, 2);
    for (unsigned turn = 0; turn < 2; turn++) {
        expectWord(first, 1);
        expectWord(second, 2);
    }
    if (addressSpaceDropPages(first, SPACES_USER_PAGE, PAGE_SIZE) != 0 ||
        addressSpaceMapZeroed(first, SPACES_USER_PAGE + PAGE_SIZE, PAGE_SIZE, PAGE_NO_EXECUTE) != 0 ||
        addressSpaceMapZeroed(first, SPACES_USER_PAGE, PAGE_SIZE, PAGE_NO_EXECUTE) != 0) {
        panic("test-spaces: the first space's page not replaced");
    }
    putWord(first, 3);
    expectWord(first, 3);
    expectWord(second, 2);
    logInfo("test-spaces: a page replaced while CPU 1 ran the other space was read anew");
}

// Linux's freed_tables: an unmap here freeing the first's tables calls CPU 1, which kept it loaded for a kernel thread,
// off it before they are freed; the call needs interrupts on. The pages were mapped without a region, which the unmap
// needs to find them.
static void tablesFreedAside(struct AddressSpace *first, const struct AddressSpaceMemory *memory) {
    if (addressSpaceAddRegion(first, SPACES_USER_PAGE, 2 * PAGE_SIZE, REGION_READ | REGION_WRITE) != 0) {
        panic("test-spaces: no region for the first space's pages");
    }
    cpuInterruptsOn();
    int unmapped = addressSpaceUnmap(first, SPACES_USER_PAGE, 2 * PAGE_SIZE);
    cpuInterruptsOff();
    if (unmapped != 0) {
        panic("test-spaces: the first space's pages not unmapped (%d)", unmapped);
    }
    if (bitmapTest(first->cores, 1)) {
        panic("test-spaces: CPU 1 still marked in the first space after its tables were freed");
    }
    expectRoot("a kernel thread after the first's tables were freed", rootOnCore1(nullptr), memory->kernelRoot);
    logInfo("test-spaces: an unmap freeing tables here called CPU 1, lazy in the space, off it");
}

static void expectAlive(unsigned before, unsigned wanted, const char *which) {
    unsigned alive = memorySpacesAlive() - before;
    if (alive != wanted) {
        panic("test-spaces: %u address spaces alive, %u wanted (%s)", alive, wanted, which);
    }
}

void threadTestSpaces(const struct AddressSpaceMemory *memory) {
    unsigned aliveBefore = memorySpacesAlive();
    struct AddressSpace *first = spaceWithPage(memory);
    struct AddressSpace *second = spaceWithPage(memory);
    uint64_t firstRoot = first->root;
    uint64_t secondRoot = second->root;
    pageReplacedAside(first, second);
    expectRoot("the first space's thread", rootOnCore1(first), firstRoot);
    // Its thread gone, this test its last user: CPU 1 keeps it loaded for kernel threads.
    expectRoot("a kernel thread after it", rootOnCore1(nullptr), firstRoot);
    tablesFreedAside(first, memory);
    // The last user's put finds no core to call: CPU 1 left at the unmap.
    addressSpacePut(first);
    expectAlive(aliveBefore, 1, "the second's");
    expectRoot("the second space's thread", rootOnCore1(second), secondRoot);
    cpuInterruptsOn();
    addressSpacePut(second);
    cpuInterruptsOff();
    expectRoot("a kernel thread after its last user", rootOnCore1(nullptr), memory->kernelRoot);
    expectAlive(aliveBefore, 0, "none");
    logInfo("test-spaces: CPU 1 ran in each space's tables, a kernel thread after each in the one loaded");
    logInfo("test-spaces: each freed at its last user's put, though CPU 1 had it loaded, CPU 1 sent to the kernel's");
}
