// Linux's qspinlock (arch/spinlock.h), on real Windows threads standing in for cores. Each test has a lock of its
// own and what the threads share is static, so threads a failed test leaves stuck neither disturb the next test nor
// write into a finished test's stack.
#include "arch/spinlock.h"
#include "test.h"
#include "thread_helpers.h"

static constexpr unsigned CORES = 8;
static struct SpinNodes nodes[CORES];
static thread_local unsigned threadCore;

static unsigned currentCore(void) {
    return threadCore;
}

// The tail a waiter on this core's node writes: the core plus one, then the node.
static uint32_t tailOf(unsigned core, unsigned node) {
    return (core + 1) << SPIN_TAIL_CORE_SHIFT | node << SPIN_TAIL_SHIFT;
}

static uint32_t lockValue(struct SpinLock *lock) {
    return __atomic_load_n(&lock->value, __ATOMIC_ACQUIRE);
}

// A thread as a core: takes the lock, notes its turn, holds the lock until let go if asked to, releases it, and notes
// its preemption count after, which must be back to none.
struct Waiter {
    struct SpinLock *lock;
    unsigned core;
    bool holdUntilLetGo;
    bool letGo;
    uint64_t countAfter;
};

static struct Waiter waiters[CORES];
static struct TestThread *threads[CORES];
static unsigned order[CORES];
static unsigned taken;

static void waiterRun(void *argument) {
    struct Waiter *waiter = argument;
    threadCore = waiter->core;
    spinLock(waiter->lock);
    unsigned turn = __atomic_load_n(&taken, __ATOMIC_RELAXED);
    // A broken lock may let in more than the test started.
    if (turn < CORES) {
        order[turn] = waiter->core;
    }
    __atomic_store_n(&taken, turn + 1, __ATOMIC_RELEASE);
    while (waiter->holdUntilLetGo && !__atomic_load_n(&waiter->letGo, __ATOMIC_ACQUIRE)) {
        testThreadYield();
    }
    spinUnlock(waiter->lock);
    waiter->countAfter = preemptCountValue();
}

static void startFresh(void) {
    spinLockUseCores(&(struct SpinCores){.nodes = nodes, .count = CORES, .thisCore = currentCore});
    taken = 0;
}

// Starts waiter index as core, waiting on lock, on its own thread.
static bool startWaiter(struct SpinLock *lock, unsigned index, unsigned core, bool holdUntilLetGo) {
    waiters[index] = (struct Waiter){.lock = lock, .core = core, .holdUntilLetGo = holdUntilLetGo};
    threads[index] = testThreadStart(waiterRun, &waiters[index]);
    return threads[index] != nullptr;
}

static unsigned takenSoFar(void) {
    return __atomic_load_n(&taken, __ATOMIC_ACQUIRE);
}

TEST(aFreeLockIsTakenAndGivenBack) {
    struct SpinLock lock = {};
    spinLock(&lock);
    CHECK_EQUAL(lock.value, SPIN_LOCKED);
    spinUnlock(&lock);
    CHECK_EQUAL(lock.value, 0u);
}

TEST(aTryFailsWhileTheLockIsHeld) {
    struct SpinLock lock = {};
    CHECK(spinTryLock(&lock));
    CHECK(!spinTryLock(&lock));
    spinUnlock(&lock);
    CHECK(spinTryLock(&lock));
    spinUnlock(&lock);
}

// Interrupts are off while the lock is held and back as they were after: on after the outer lock, still off after an
// inner one taken with them already off.
TEST(theInterruptSavingFormHoldsInterruptsOffAndRestoresThem) {
    struct SpinLock outer = {};
    struct SpinLock inner = {};
    cpuInterruptsOn();
    uint64_t outerFlags = spinLockIrqSave(&outer);
    CHECK(!fakeInterruptsOn);
    uint64_t innerFlags = spinLockIrqSave(&inner);
    CHECK_EQUAL(inner.value, SPIN_LOCKED);
    spinUnlockIrqRestore(&inner, innerFlags);
    CHECK(!fakeInterruptsOn);
    CHECK_EQUAL(inner.value, 0u);
    spinUnlockIrqRestore(&outer, outerFlags);
    CHECK(fakeInterruptsOn);
    CHECK_EQUAL(outer.value, 0u);
}

// The second core sets pending and spins on the word; the third queues on its node and is named by the tail. Each
// release hands over: the pending one takes the lock, then the queued one, and the tail is cleared with the last.
TEST(theSecondWaiterIsPendingAndTheThirdQueues) {
    static struct SpinLock lock;
    startFresh();
    spinLock(&lock);
    REQUIRE(startWaiter(&lock, 0, 1, true));
    TEST_WAIT_FOR(lockValue(&lock) == (SPIN_LOCKED | SPIN_PENDING));
    REQUIRE(startWaiter(&lock, 1, 2, true));
    TEST_WAIT_FOR(lockValue(&lock) == (SPIN_LOCKED | SPIN_PENDING | tailOf(2, 0)));

    spinUnlock(&lock);
    TEST_WAIT_FOR(takenSoFar() == 1);
    CHECK_EQUAL(order[0], 1u);
    CHECK_EQUAL(lockValue(&lock), SPIN_LOCKED | tailOf(2, 0));

    __atomic_store_n(&waiters[0].letGo, true, __ATOMIC_RELEASE);
    TEST_WAIT_FOR(takenSoFar() == 2);
    CHECK_EQUAL(order[1], 2u);
    CHECK_EQUAL(lockValue(&lock), SPIN_LOCKED);

    __atomic_store_n(&waiters[1].letGo, true, __ATOMIC_RELEASE);
    REQUIRE(testThreadJoin(threads[0]));
    REQUIRE(testThreadJoin(threads[1]));
    CHECK_EQUAL(lockValue(&lock), 0u);
    CHECK_EQUAL(nodes[2].node[0].count, 0);
}

// Waiters get the lock in the order they came: first come, first served.
TEST(waitersTakeTheLockInTheOrderTheyCame) {
    static struct SpinLock lock;
    startFresh();
    spinLock(&lock);
    for (unsigned core = 1; core < CORES; core++) {
        REQUIRE(startWaiter(&lock, core - 1, core, false));
        uint32_t seen = core == 1 ? SPIN_LOCKED | SPIN_PENDING : SPIN_LOCKED | SPIN_PENDING | tailOf(core, 0);
        TEST_WAIT_FOR(lockValue(&lock) == seen);
    }
    spinUnlock(&lock);
    for (unsigned core = 1; core < CORES; core++) {
        REQUIRE(testThreadJoin(threads[core - 1]));
    }
    for (unsigned core = 1; core < CORES; core++) {
        CHECK_EQUAL(order[core - 1], core);
        CHECK_EQUAL(nodes[core].node[0].count, 0);
    }
    CHECK_EQUAL(lockValue(&lock), 0u);
}

// A waiter that set pending and then found a queue already there clears pending again and queues behind it: the race
// is made by calling the slow path with the word as the fast path saw it before core 5 queued.
static struct SpinLock staleLock;

static void slowPathWithStaleWord(void *argument) {
    threadCore = (unsigned)(uintptr_t)argument;
    spinLockSlow(&staleLock, SPIN_LOCKED);
    __atomic_store_n(&taken, 1, __ATOMIC_RELEASE);
    spinUnlock(&staleLock);
}

TEST(aWaiterFindingAQueueAfterSettingPendingUndoesIt) {
    startFresh();
    nodes[5].node[0] = (struct SpinNode){};
    staleLock.value = SPIN_LOCKED | tailOf(5, 0);
    REQUIRE((threads[0] = testThreadStart(slowPathWithStaleWord, (void *)(uintptr_t)6)) != nullptr);
    TEST_WAIT_FOR(__atomic_load_n(&nodes[5].node[0].next, __ATOMIC_ACQUIRE) == &nodes[6].node[0]);
    CHECK_EQUAL(lockValue(&staleLock), SPIN_LOCKED | tailOf(6, 0));

    // Core 5 releases the lock and hands its queue on, as it would.
    __atomic_store_n(&staleLock.locked, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&nodes[6].node[0].locked, 1, __ATOMIC_RELEASE);
    REQUIRE(testThreadJoin(threads[0]));
    CHECK_EQUAL(takenSoFar(), 1u);
    CHECK_EQUAL(lockValue(&staleLock), 0u);
}

// A waiter about to queue finds the owner gone and takes the lock at once, holding preemption off once, as spinLock
// already did: Linux's slow path tries without counting (queued_spin_trylock). The race is made by calling the slow
// path with a word naming a queue that has since left.
static struct SpinLock goneLock;
static uint64_t goneCountAfter;

static void slowPathFindingTheOwnerGone(void *argument) {
    threadCore = (unsigned)(uintptr_t)argument;
    preemptDisable();
    spinLockSlow(&goneLock, SPIN_LOCKED | tailOf(5, 0));
    __atomic_store_n(&taken, 1, __ATOMIC_RELEASE);
    spinUnlock(&goneLock);
    goneCountAfter = preemptCountValue();
}

TEST(aWaiterFindingTheOwnerGoneAsItQueuesHoldsPreemptionOffOnce) {
    startFresh();
    REQUIRE((threads[0] = testThreadStart(slowPathFindingTheOwnerGone, (void *)(uintptr_t)6)) != nullptr);
    REQUIRE(testThreadJoin(threads[0]));
    CHECK_EQUAL(takenSoFar(), 1u);
    CHECK_EQUAL(goneCountAfter, 0u);
    CHECK_EQUAL(lockValue(&goneLock), 0u);
    CHECK_EQUAL(nodes[6].node[0].count, 0);
}

// A waiter interrupted on its core queues the interrupt's wait on the core's next node, as Linux's qnodes; past the
// four nodes, it spins on the trylock and queues nowhere.
TEST(aNestedWaiterQueuesOnTheCoresNextNode) {
    static struct SpinLock lock;
    startFresh();
    nodes[3].node[0].count = 1;
    spinLock(&lock);
    REQUIRE(startWaiter(&lock, 0, 1, false));
    TEST_WAIT_FOR(lockValue(&lock) == (SPIN_LOCKED | SPIN_PENDING));
    REQUIRE(startWaiter(&lock, 1, 3, false));
    TEST_WAIT_FOR(lockValue(&lock) == (SPIN_LOCKED | SPIN_PENDING | tailOf(3, 1)));
    spinUnlock(&lock);
    REQUIRE(testThreadJoin(threads[0]));
    REQUIRE(testThreadJoin(threads[1]));
    CHECK_EQUAL(nodes[3].node[0].count, 1);
    nodes[3].node[0].count = 0;
}

TEST(pastTheFourNodesAWaiterSpinsWithoutQueuing) {
    static struct SpinLock lock;
    startFresh();
    nodes[4].node[0].count = SPIN_NODES;
    spinLock(&lock);
    REQUIRE(startWaiter(&lock, 0, 1, false));
    TEST_WAIT_FOR(lockValue(&lock) == (SPIN_LOCKED | SPIN_PENDING));
    REQUIRE(startWaiter(&lock, 1, 4, false));
    // It never writes the tail: give its thread time to spin, then look.
    for (unsigned yields = 0; yields < 1000; yields++) {
        testThreadYield();
    }
    CHECK_EQUAL(lockValue(&lock), SPIN_LOCKED | SPIN_PENDING);
    spinUnlock(&lock);
    REQUIRE(testThreadJoin(threads[0]));
    REQUIRE(testThreadJoin(threads[1]));
    CHECK_EQUAL(takenSoFar(), 2u);
    CHECK_EQUAL(waiters[1].countAfter, 0u);
    CHECK_EQUAL(nodes[4].node[0].count, (int32_t)SPIN_NODES);
    nodes[4].node[0].count = 0;
}

// Every core adds to one counter under the lock, read and written apart so a lost update shows: the total is exact.
static constexpr unsigned ADDS_A_CORE = 200'000;
static struct SpinLock counterLock;
static volatile uint64_t counter;

static void addMany(void *argument) {
    threadCore = (unsigned)(uintptr_t)argument;
    for (unsigned index = 0; index < ADDS_A_CORE; index++) {
        spinLock(&counterLock);
        uint64_t seen = counter;
        counter = seen + 1;
        spinUnlock(&counterLock);
    }
}

TEST(everyAddUnderTheLockCounts) {
    startFresh();
    for (unsigned core = 0; core < CORES; core++) {
        REQUIRE((threads[core] = testThreadStart(addMany, (void *)(uintptr_t)core)) != nullptr);
    }
    for (unsigned core = 0; core < CORES; core++) {
        REQUIRE(testThreadJoin(threads[core]));
    }
    CHECK_EQUAL(counter, (uint64_t)CORES * ADDS_A_CORE);
    CHECK_EQUAL(lockValue(&counterLock), 0u);
    for (unsigned core = 0; core < CORES; core++) {
        CHECK_EQUAL(nodes[core].node[0].count, 0);
    }
}
