// The sleeping reader-writer lock (sched/rwsem.h) on one core, its threads run for real as wait_test.c's: the test
// itself (the idle thread, which never sleeps) holds the lock on the fast paths, threads queue behind it. Readers
// share it, writers hold it alone, a waiting writer queues new readers, readers queued behind a writer are let in
// together, the handoff after Linux's 4 ms, downgrade.
#include "arch/preempt.h"
#include "fake_core.h"
#include "sched/rwsem.h"
#include "sched/wait.h"
#include "test.h"

static struct FakeCore core;
static struct RwSemaphore lock;
// Threads told to hold the lock wait here, still holding it, until it opens.
static struct WaitQueue gate;
static bool gateOpen;

static constexpr size_t STEPS_MOST = 600;
static int steps[STEPS_MOST];
static size_t stepCount;

static void setUp(void) {
    fakeCoreStart(&core, 2'100'000, 1'000'000'000);
    rwsemInit(&lock);
    waitQueueInit(&gate);
    gateOpen = false;
    stepCount = 0;
}

static void record(int value) {
    if (stepCount < STEPS_MOST) {
        steps[stepCount++] = value;
    }
}

// What a thread does: takes the lock to read or write, records its tag, waits at the gate if told to hold, lets go
// and records its tag negated.
struct Locker {
    int tag;
    bool write;
    bool hold;
};

static void lockOnce(void *argument) {
    const struct Locker *locker = argument;
    if (locker->write) {
        rwsemWriteLock(&lock);
    } else {
        rwsemReadLock(&lock);
    }
    record(locker->tag);
    if (locker->hold) {
        waitEvent(&gate, gateOpen);
    }
    if (locker->write) {
        rwsemWriteUnlock(&lock);
    } else {
        rwsemReadUnlock(&lock);
    }
    record(-locker->tag);
}

static void start(struct Locker *locker) {
    struct Thread *thread = threadMake(&core.queue, lockOnce, locker, "locker");
    REQUIRE(thread != nullptr);
    runQueueAdd(&core.queue, thread);
}

static void openGate(void) {
    gateOpen = true;
    wakeUpAll(&gate);
}

static uint64_t count(void) {
    return __atomic_load_n(&lock.count, __ATOMIC_RELAXED);
}

TEST(aFreeLockIsTakenAtOnceForReadingOrWriting) {
    setUp();
    CHECK(rwsemReadTryLock(&lock));
    CHECK(rwsemReadTryLock(&lock));
    CHECK_EQUAL(count(), 2 * RWSEM_READER_BIAS);
    CHECK(!rwsemWriteTryLock(&lock));
    rwsemReadUnlock(&lock);
    rwsemReadUnlock(&lock);
    CHECK_EQUAL(count(), 0);
    CHECK(rwsemWriteTryLock(&lock));
    CHECK_EQUAL(count(), RWSEM_WRITER_LOCKED);
    CHECK(lock.owner == currentThread());
    CHECK(!rwsemReadTryLock(&lock));
    CHECK(!rwsemWriteTryLock(&lock));
    CHECK_EQUAL(count(), RWSEM_WRITER_LOCKED);
    rwsemWriteUnlock(&lock);
    CHECK_EQUAL(count(), 0);
    CHECK(lock.owner == nullptr);
}

TEST(readersShareTheLock) {
    setUp();
    rwsemReadLock(&lock);
    struct Locker readers[] = {{.tag = 1, .hold = true}, {.tag = 2, .hold = true}};
    start(&readers[0]);
    start(&readers[1]);
    // Both in while the test reads too.
    CHECK_EQUAL(stepCount, 2);
    CHECK_EQUAL(count(), 3 * RWSEM_READER_BIAS);
    openGate();
    CHECK_EQUAL(stepCount, 4);
    rwsemReadUnlock(&lock);
    CHECK_EQUAL(count(), 0);
}

TEST(aWriterWaitsForTheReadersAndIsWokenByTheLast) {
    setUp();
    rwsemReadLock(&lock);
    struct Locker reader = {.tag = 1, .hold = true};
    struct Locker writer = {.tag = 2, .write = true};
    start(&reader);
    start(&writer);
    CHECK_EQUAL(stepCount, 1);
    CHECK_EQUAL(count(), 2 * RWSEM_READER_BIAS | RWSEM_FLAG_WAITERS);
    rwsemReadUnlock(&lock);
    CHECK_EQUAL(stepCount, 1);
    openGate();
    // The reader out, then the writer in and out, the waiters' bit gone with the last.
    REQUIRE_EQUAL(stepCount, 4);
    CHECK_EQUAL(steps[1], -1);
    CHECK_EQUAL(steps[2], 2);
    CHECK_EQUAL(count(), 0);
    CHECK(listEmpty(&lock.waiters));
}

TEST(aWaitingWriterQueuesNewReaders) {
    setUp();
    rwsemReadLock(&lock);
    struct Locker writer = {.tag = 1, .write = true};
    struct Locker reader = {.tag = 2};
    start(&writer);
    start(&reader);
    // The reader could have shared the test's hold, but a writer waits.
    CHECK_EQUAL(stepCount, 0);
    CHECK(!rwsemReadTryLock(&lock));
    rwsemReadUnlock(&lock);
    REQUIRE_EQUAL(stepCount, 4);
    CHECK_EQUAL(steps[0], 1);
    CHECK_EQUAL(count(), 0);
}

TEST(aWriterHoldsTheLockAlone) {
    setUp();
    rwsemWriteLock(&lock);
    struct Locker writer = {.tag = 1, .write = true};
    struct Locker reader = {.tag = 2};
    start(&writer);
    start(&reader);
    CHECK_EQUAL(stepCount, 0);
    rwsemWriteUnlock(&lock);
    // The writer came first, so it goes first; the reader after it lets go.
    REQUIRE_EQUAL(stepCount, 4);
    CHECK_EQUAL(steps[0], 1);
    CHECK_EQUAL(count(), 0);
}

// Linux's phase-fair rule: with a reader first in line, every queued reader is let in, past the writer between them.
TEST(readersQueuedBehindAWriterAreLetInTogetherPastAWaitingWriter) {
    setUp();
    rwsemWriteLock(&lock);
    struct Locker lockers[] = {
        {.tag = 1, .hold = true},
        {.tag = 2, .write = true},
        {.tag = 3, .hold = true},
    };
    for (unsigned index = 0; index < 3; index++) {
        start(&lockers[index]);
    }
    rwsemWriteUnlock(&lock);
    REQUIRE_EQUAL(stepCount, 2);
    CHECK_EQUAL(steps[0] + steps[1], 4);
    CHECK_EQUAL(count(), 2 * RWSEM_READER_BIAS | RWSEM_FLAG_WAITERS);
    openGate();
    CHECK_EQUAL(stepCount, 6);
    CHECK_EQUAL(count(), 0);
}

// The readers are counted in before any runs, and no more than Linux's 256 a wake; the last of them out wakes the rest.
TEST(oneWakeLetsInAtMost256Readers) {
    setUp();
    rwsemWriteLock(&lock);
    static struct Locker readers[RWSEM_READERS_WAKE_MOST + 1];
    for (unsigned index = 0; index <= RWSEM_READERS_WAKE_MOST; index++) {
        readers[index] = (struct Locker){.tag = (int)index + 1};
        start(&readers[index]);
    }
    preemptDisable();
    rwsemWriteUnlock(&lock);
    CHECK_EQUAL(count(), RWSEM_READERS_WAKE_MOST * RWSEM_READER_BIAS | RWSEM_FLAG_WAITERS);
    CHECK_EQUAL(stepCount, 0);
    preemptEnable();
    CHECK_EQUAL(stepCount, 2 * (RWSEM_READERS_WAKE_MOST + 1));
    CHECK_EQUAL(count(), 0);
}

// A writer woken, then beaten to the lock by a reader (Linux's reader stealing), before and after Linux's 4 ms in the
// queue: only after does it set the handoff, which keeps the next reader out.
static void writerBeatenByAReader(uint64_t waited_ns) {
    rwsemWriteLock(&lock);
    static struct Locker writer = {.tag = 1, .write = true};
    start(&writer);
    core.nowNs += waited_ns;
    preemptDisable();
    rwsemWriteUnlock(&lock);
    // Free but for the waiter woken and not yet run: the test's read lock takes it without a sleep.
    rwsemReadLock(&lock);
    preemptEnable();
    CHECK_EQUAL(stepCount, 0);
}

TEST(aWriterWaitingPastTheTimeoutSetsTheHandoff) {
    setUp();
    writerBeatenByAReader(RWSEM_WAIT_TIMEOUT_NS + 1);
    CHECK_EQUAL(count(), RWSEM_READER_BIAS | RWSEM_FLAG_WAITERS | RWSEM_FLAG_HANDOFF);
    rwsemReadUnlock(&lock);
    CHECK_EQUAL(stepCount, 2);
    CHECK_EQUAL(count(), 0);
}

TEST(aWriterWaitingLessThanTheTimeoutSetsNoHandoff) {
    setUp();
    writerBeatenByAReader(RWSEM_WAIT_TIMEOUT_NS);
    CHECK_EQUAL(count(), RWSEM_READER_BIAS | RWSEM_FLAG_WAITERS);
    rwsemReadUnlock(&lock);
    CHECK_EQUAL(stepCount, 2);
    CHECK_EQUAL(count(), 0);
}

// The lock free again, the writer woken and a new reader run before it (a new thread's shorter deadline): the reader
// would steal the lock, but the handoff queues it behind the writer.
TEST(theHandoffKeepsAStealingReaderOut) {
    setUp();
    writerBeatenByAReader(RWSEM_WAIT_TIMEOUT_NS + 1);
    struct Locker reader = {.tag = 2};
    preemptDisable();
    rwsemReadUnlock(&lock);
    start(&reader);
    preemptEnable();
    REQUIRE_EQUAL(stepCount, 4);
    CHECK_EQUAL(steps[0], 1);
    CHECK_EQUAL(count(), 0);
}

TEST(aDowngradeLetsTheQueuedReadersInButNotAWriter) {
    setUp();
    rwsemWriteLock(&lock);
    struct Locker lockers[] = {
        {.tag = 1},
        {.tag = 2, .write = true},
        {.tag = 3},
    };
    for (unsigned index = 0; index < 3; index++) {
        start(&lockers[index]);
    }
    rwsemDowngrade(&lock);
    CHECK(lock.owner == nullptr);
    // Both readers in and out while the test still reads; the writer waits for it.
    REQUIRE_EQUAL(stepCount, 4);
    CHECK_EQUAL(count(), RWSEM_READER_BIAS | RWSEM_FLAG_WAITERS);
    rwsemReadUnlock(&lock);
    CHECK_EQUAL(stepCount, 6);
    CHECK_EQUAL(steps[4], 2);
    CHECK_EQUAL(count(), 0);
}

// The downgrader still holds it, so a writer first in line is left asleep: no switch into it.
TEST(aDowngradeWakesNoWriter) {
    setUp();
    rwsemWriteLock(&lock);
    struct Locker writer = {.tag = 1, .write = true};
    start(&writer);
    unsigned switches = core.runningCount;
    rwsemDowngrade(&lock);
    CHECK_EQUAL(core.runningCount, switches);
    CHECK_EQUAL(count(), RWSEM_READER_BIAS | RWSEM_FLAG_WAITERS);
    rwsemReadUnlock(&lock);
    CHECK_EQUAL(stepCount, 2);
}
