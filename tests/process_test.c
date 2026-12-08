// Threads' IDs (sched/thread_id.h), processes (proc/process.h) and the calls about them, against Linux v6.12's
// kernel/pid.c, kernel/sys.c and kernel/fork.c.
#include "arch/spinlock.h"
#include "fake_core.h"
#include "lib/errno.h"
#include "proc/process.h"
#include "sched/thread_id.h"
#include "syscall/handlers.h"
#include "test.h"
#include "thread_helpers.h"

#include <stdlib.h>

static int nodesLive;
static int nodesAllowed;

static void *allocateNode(void) {
    if (__atomic_sub_fetch(&nodesAllowed, 1, __ATOMIC_RELAXED) < 0) {
        return nullptr;
    }
    __atomic_add_fetch(&nodesLive, 1, __ATOMIC_RELAXED);
    return calloc(1, sizeof(struct IdNode));
}

static void freeNode(struct IdNode *node) {
    __atomic_sub_fetch(&nodesLive, 1, __ATOMIC_RELAXED);
    free(node);
}

static struct ThreadIds idsUpTo(uint32_t end) {
    nodesLive = 0;
    nodesAllowed = 1'000'000;
    return (struct ThreadIds){.end = end, .allocateNode = allocateNode, .freeNode = freeNode};
}

static int64_t take(struct ThreadIds *ids) {
    uint32_t id = 0;
    int error = threadIdTake(ids, &id);
    return error != 0 ? error : (int64_t)id;
}

// pid_idr_init: 1024 a core once that passes 32768, 4 Mi at most.
TEST(theIdsEndWhereLinuxsDo) {
    CHECK_EQUAL(threadIdsEnd(1), 32'768u);
    CHECK_EQUAL(threadIdsEnd(32), 32'768u);
    CHECK_EQUAL(threadIdsEnd(33), 33'792u);
    CHECK_EQUAL(threadIdsEnd(4095), 4'193'280u);
    CHECK_EQUAL(threadIdsEnd(4096), 4'194'304u);
    CHECK_EQUAL(threadIdsEnd(UINT32_MAX), 4'194'304u);
}

// From 1, a freed one not used again until the numbers wrap, to 300 (RESERVED_PIDS), though 1 to 299 are free; none
// left is -EAGAIN.
TEST(idsGoUpThenWrapTo300) {
    struct ThreadIds ids = idsUpTo(1000);
    CHECK_EQUAL(take(&ids), 1);
    threadIdRelease(&ids, 1);
    for (int64_t id = 2; id < 1000; id++) {
        REQUIRE_EQUAL(take(&ids), id);
    }
    for (uint32_t id = 2; id < 300; id++) {
        threadIdRelease(&ids, id);
    }
    CHECK_EQUAL(take(&ids), (int64_t)-EAGAIN);
    threadIdRelease(&ids, 300);
    threadIdRelease(&ids, 500);
    CHECK_EQUAL(take(&ids), 300);
    CHECK_EQUAL(take(&ids), 500);
    CHECK_EQUAL(take(&ids), (int64_t)-EAGAIN);
    for (uint32_t id = 300; id < 1000; id++) {
        threadIdRelease(&ids, id);
    }
    CHECK_EQUAL(nodesLive, 0);
}

// ID 64 needs two nodes (a second leaf, a root): with one, nothing is taken or kept.
TEST(anIdWithoutMemoryIsRefused) {
    struct ThreadIds ids = idsUpTo(1000);
    for (int64_t id = 1; id < 64; id++) {
        REQUIRE_EQUAL(take(&ids), id);
    }
    nodesAllowed = 1;
    CHECK_EQUAL(take(&ids), (int64_t)-ENOMEM);
    CHECK_EQUAL(nodesLive, 1);
    nodesAllowed = 2;
    CHECK_EQUAL(take(&ids), 64);
    for (uint32_t id = 1; id < 65; id++) {
        threadIdRelease(&ids, id);
    }
    CHECK_EQUAL(nodesLive, 0);
}

static struct FakeCore core;

static void runAll(void) {
    for (unsigned turn = 0; turn < 10 && !runQueueOnlyIdle(&core.queue); turn++) {
        threadYield();
    }
}

static void doNothing(void *) {}

// Found only once published, each find a reference; not after its ID is released.
TEST(aThreadIsFoundByItsIdWhilePublished) {
    fakeCoreStart(&core, 2'100'000, 1'000'000'000);
    struct ThreadIds ids = idsUpTo(1000);
    struct Thread *thread = threadMake(&core.queue, doNothing, nullptr, "found");
    REQUIRE(thread != nullptr);
    REQUIRE_EQUAL(threadIdTake(&ids, &thread->id), 0);
    CHECK_EQUAL(threadIdFind(&ids, thread->id), nullptr);
    threadIdPublish(&ids, thread);
    CHECK_EQUAL(threadIdFind(&ids, thread->id), thread);
    CHECK_EQUAL(thread->references.refs, 2);
    CHECK_EQUAL(threadIdFind(&ids, thread->id + 1), nullptr);
    threadIdRelease(&ids, thread->id);
    CHECK_EQUAL(threadIdFind(&ids, thread->id), nullptr);
    CHECK_EQUAL(thread->references.refs, 2);
    runQueueAdd(&core.queue, thread);
    runAll();
    CHECK_EQUAL(core.exits, 1u);
    CHECK_EQUAL(core.exitingLast, thread);
    threadPut(thread);
    CHECK_EQUAL(core.threadsFreed, 1u);
}

static constexpr unsigned CORES = 4;
static struct SpinNodes nodes[CORES];
static thread_local unsigned threadCore;

static unsigned currentCore(void) {
    return threadCore;
}

static struct ThreadIds sharedIds;
static uint8_t owners[2000];
static unsigned sharedTwice;

// Takes and gives back IDs, each owned by one core at a time.
static void takeAndRelease(void *argument) {
    threadCore = (unsigned)(uintptr_t)argument;
    for (unsigned round = 0; round < 300; round++) {
        uint32_t held[100];
        for (unsigned index = 0; index < 100; index++) {
            if (threadIdTake(&sharedIds, &held[index]) != 0 ||
                __atomic_exchange_n(&owners[held[index]], 1, __ATOMIC_RELAXED) != 0) {
                __atomic_add_fetch(&sharedTwice, 1, __ATOMIC_RELAXED);
                return;
            }
        }
        for (unsigned index = 0; index < 100; index++) {
            __atomic_store_n(&owners[held[index]], 0, __ATOMIC_RELAXED);
            threadIdRelease(&sharedIds, held[index]);
        }
    }
}

TEST(coresNeverShareAnId) {
    spinLockUseCores(&(struct SpinCores){.nodes = nodes, .count = CORES, .thisCore = currentCore});
    sharedIds = idsUpTo(2000);
    sharedTwice = 0;
    struct TestThread *threads[CORES];
    for (unsigned index = 0; index < CORES; index++) {
        threads[index] = testThreadStart(takeAndRelease, (void *)(uintptr_t)index);
        REQUIRE(threads[index] != nullptr);
    }
    for (unsigned index = 0; index < CORES; index++) {
        REQUIRE(testThreadJoin(threads[index]));
    }
    CHECK_EQUAL(sharedTwice, 0u);
    CHECK_EQUAL(nodesLive, 0);
}

static struct Process *freedLast;
static unsigned freedCount;
static const char *brokenProblem;

void processFree(struct Process *process) {
    freedLast = process;
    freedCount++;
}

void processReferenceBroken(const struct Process *, const char *problem) {
    brokenProblem = problem;
}

// What the calls answered a thread, then its exit.
struct Answers {
    int64_t pid;
    int64_t tid;
    int64_t ppid;
    int64_t setTid;
};

static void ask(void *argument) {
    struct Answers *answers = argument;
    struct InterruptFrame frame = {.rdi = 0xffff800000000000};
    answers->pid = sysGetpid(&frame);
    answers->tid = sysGettid(&frame);
    answers->ppid = sysGetppid(&frame);
    answers->setTid = sysSetTidAddress(&frame);
    processExit(11);
}

// A second thread, as clone will make one: its own ID, the process's shared, kept while a thread's struct is held
// though it exited, freed with the last.
TEST(aProcessIsItsFirstThreadsId) {
    fakeCoreStart(&core, 2'100'000, 1'000'000'000);
    freedCount = 0;
    brokenProblem = nullptr;
    struct Process process = {};
    struct Answers answers[2] = {};
    struct Thread *threads[2];
    for (unsigned index = 0; index < 2; index++) {
        threads[index] = threadMake(&core.queue, ask, &answers[index], "asks");
        REQUIRE(threads[index] != nullptr);
        threads[index]->id = 70 + index;
        threadGet(threads[index]);
    }
    processStart(&process, threads[0]);
    refcountGet(&process.references);
    threads[1]->process = &process;
    for (unsigned index = 0; index < 2; index++) {
        runQueueAdd(&core.queue, threads[index]);
        runAll();
        CHECK_EQUAL(answers[index].pid, 70);
        CHECK_EQUAL(answers[index].tid, 70 + (int64_t)index);
        CHECK_EQUAL(answers[index].ppid, 0);
        CHECK_EQUAL(answers[index].setTid, 70 + (int64_t)index);
        CHECK_EQUAL(threads[index]->clearChildTid, 0xffff800000000000);
        CHECK_EQUAL(threads[index]->exitCode, 11);
        CHECK_EQUAL(threads[index]->process, &process);
        CHECK_EQUAL(freedCount, 0u);
        threadPut(threads[index]);
    }
    CHECK_EQUAL(freedCount, 1u);
    CHECK_EQUAL(freedLast, &process);
    CHECK_EQUAL(brokenProblem, (const char *)nullptr);
}

// A count already at 0: reported, never freed again.
TEST(aProcessLetGoTwiceIsReportedNotFreed) {
    fakeCoreStart(&core, 2'100'000, 1'000'000'000);
    freedCount = 0;
    brokenProblem = nullptr;
    struct Process process = {};
    struct Answers answers = {};
    struct Thread *thread = threadMake(&core.queue, ask, &answers, "twice");
    REQUIRE(thread != nullptr);
    processStart(&process, thread);
    refcountInit(&process.references, 0);
    runQueueAdd(&core.queue, thread);
    runAll();
    CHECK_EQUAL(freedCount, 0u);
    CHECK_EQUAL(brokenProblem, "underflow; use-after-free");
}

TEST(theIdCallsHaveLinuxsNumbers) {
    CHECK_EQUAL(syscallHandlers[39], sysGetpid);
    CHECK_EQUAL(syscallHandlers[110], sysGetppid);
    CHECK_EQUAL(syscallHandlers[186], sysGettid);
    CHECK_EQUAL(syscallHandlers[218], sysSetTidAddress);
}
