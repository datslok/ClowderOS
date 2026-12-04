// Threads on one core (sched/thread.h), run for real on Windows: the test is the core's idle thread, the others run on
// heap stacks through the real switch, yielding to each other in turn and exiting.
#include "arch/interrupt_flag.h"
#include "sched/thread.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

// The memory behind the queue: heap stacks and threads, each allocation and free counted, one failure planted on
// demand; what the queue reported.
struct FakeMemory {
    unsigned stacksMade;
    unsigned stacksFreed;
    unsigned threadsMade;
    unsigned threadsFreed;
    bool failStack;
    bool failThread;
    struct Thread *corrupted;
    struct Thread *runningLast;
    unsigned runningCount;
};

static void *allocateStack(void *context) {
    struct FakeMemory *memory = context;
    if (memory->failStack) {
        return nullptr;
    }
    memory->stacksMade++;
    return calloc(1, KERNEL_STACK_SIZE);
}

static void freeStack(void *context, void *stack) {
    struct FakeMemory *memory = context;
    memory->stacksFreed++;
    free(stack);
}

static struct Thread *allocateThread(void *context) {
    struct FakeMemory *memory = context;
    if (memory->failThread) {
        return nullptr;
    }
    memory->threadsMade++;
    return calloc(1, sizeof(struct Thread));
}

static void freeThread(void *context, struct Thread *thread) {
    struct FakeMemory *memory = context;
    memory->threadsFreed++;
    free(thread);
}

static void stackCorrupted(void *context, struct Thread *thread) {
    struct FakeMemory *memory = context;
    memory->corrupted = thread;
    // Repaired, as the kernel would have panicked: the test goes on.
    *(uint64_t *)thread->stack = STACK_END_MAGIC;
}

static void running(void *context, struct Thread *thread) {
    struct FakeMemory *memory = context;
    memory->runningLast = thread;
    memory->runningCount++;
}

static struct FakeMemory memory;
static struct RunQueue queue;
static struct Thread idle;
static alignas(16) uint8_t idleStack[64];

static void setUp(void) {
    memory = (struct FakeMemory){};
    threadAdopt(&idle, "idle", idleStack);
    runQueueInit(&queue, &idle,
                 (struct ThreadMemory){
                     .allocateStack = allocateStack,
                     .freeStack = freeStack,
                     .allocateThread = allocateThread,
                     .freeThread = freeThread,
                     .stackCorrupted = stackCorrupted,
                     .running = running,
                     .context = &memory,
                 });
    fakeInterruptsOn = true;
}

// The idle thread yields until every other thread has exited.
static void runUntilAllExit(void) {
    for (unsigned turn = 0; turn < 100 && !runQueueOnlyIdle(&queue); turn++) {
        runQueueYield(&queue);
    }
}

// What the threads did, in order.
static constexpr size_t STEPS_MOST = 32;
static int steps[STEPS_MOST];
static size_t stepCount;
static bool interruptsOnInThread;

static void record(int value) {
    if (stepCount < STEPS_MOST) {
        steps[stepCount++] = value;
    }
}

// Records its tag, yields, records it again: two turns.
static void twoTurns(void *argument) {
    int tag = *(int *)argument;
    interruptsOnInThread = fakeInterruptsOn;
    record(tag);
    runQueueYield(&queue);
    record(tag);
}

static struct Thread *make(int *tag) {
    return threadMake(&queue, twoTurns, tag, "two-turns");
}

TEST(threadsTakeTurnsInTheOrderTheyWereAdded) {
    setUp();
    stepCount = 0;
    int tags[3] = {1, 2, 3};
    for (int index = 0; index < 3; index++) {
        struct Thread *thread = make(&tags[index]);
        REQUIRE(thread != nullptr);
        runQueueAdd(&queue, thread);
    }
    runUntilAllExit();
    int expected[] = {1, 2, 3, 1, 2, 3};
    REQUIRE_EQUAL(stepCount, 6);
    for (size_t index = 0; index < 6; index++) {
        CHECK_EQUAL(steps[index], expected[index]);
    }
    CHECK_EQUAL(queue.current, &idle);
}

TEST(aNewThreadRunsWithInterruptsOn) {
    setUp();
    int tag = 1;
    runQueueAdd(&queue, make(&tag));
    interruptsOnInThread = false;
    runUntilAllExit();
    CHECK(interruptsOnInThread);
}

TEST(theQueueIsToldOfEachThreadOnceItRuns) {
    setUp();
    int tag = 1;
    struct Thread *thread = make(&tag);
    runQueueAdd(&queue, thread);
    runQueueYield(&queue);
    // The thread ran once and yielded back: told of it, then of the idle thread.
    CHECK_EQUAL(memory.runningCount, 2);
    CHECK_EQUAL(memory.runningLast, &idle);
    runUntilAllExit();
}

TEST(yieldingWithNothingElseReadyKeepsRunning) {
    setUp();
    runQueueYield(&queue);
    CHECK_EQUAL(queue.current, &idle);
    CHECK_EQUAL(memory.runningCount, 0);
    CHECK(fakeInterruptsOn);
}

TEST(anExitedThreadIsFreedItsStackCached) {
    setUp();
    int tag = 1;
    runQueueAdd(&queue, make(&tag));
    runUntilAllExit();
    CHECK_EQUAL(memory.threadsFreed, 1);
    CHECK_EQUAL(memory.stacksFreed, 0);
    CHECK_EQUAL(queue.cachedCount, 1);
}

TEST(stacksPastTheCacheAreFreed) {
    setUp();
    int tags[3] = {1, 2, 3};
    for (int index = 0; index < 3; index++) {
        runQueueAdd(&queue, make(&tags[index]));
    }
    runUntilAllExit();
    CHECK_EQUAL(memory.threadsFreed, 3);
    CHECK_EQUAL(queue.cachedCount, STACK_CACHE_SIZE);
    CHECK_EQUAL(memory.stacksFreed, 3 - STACK_CACHE_SIZE);
}

TEST(aCachedStackIsReusedCleared) {
    setUp();
    int tag = 1;
    runQueueAdd(&queue, make(&tag));
    runUntilAllExit();
    struct Thread *again = make(&tag);
    REQUIRE(again != nullptr);
    CHECK_EQUAL(memory.stacksMade, 1);
    CHECK_EQUAL(queue.cachedCount, 0);
    // Cleared up to the new frame, as Linux clears a reused stack: no stale pointers from the thread before.
    const uint8_t *bytes = again->stack;
    size_t dirty = 0;
    for (size_t index = sizeof(uint64_t); index < KERNEL_STACK_SIZE - 256; index++) {
        dirty += bytes[index] != 0;
    }
    CHECK_EQUAL(dirty, 0);
    runQueueAdd(&queue, again);
    runUntilAllExit();
}

TEST(aNewThreadsStackEndsInTheMagic) {
    setUp();
    int tag = 1;
    struct Thread *thread = make(&tag);
    REQUIRE(thread != nullptr);
    CHECK_EQUAL(*(const uint64_t *)thread->stack, STACK_END_MAGIC);
    CHECK_EQUAL(*(const uint64_t *)idleStack, STACK_END_MAGIC);
    runQueueAdd(&queue, thread);
    runUntilAllExit();
}

static void overwriteStackEnd(void *) {
    *(uint64_t *)queue.current->stack = 0;
    runQueueYield(&queue);
}

TEST(anOverwrittenStackEndIsReportedAtTheSwitch) {
    setUp();
    struct Thread *thread = threadMake(&queue, overwriteStackEnd, nullptr, "overwrite");
    REQUIRE(thread != nullptr);
    runQueueAdd(&queue, thread);
    runUntilAllExit();
    CHECK_EQUAL(memory.corrupted, thread);
}

TEST(aThreadIsNamedTruncatedAsLinux) {
    setUp();
    int tag = 1;
    struct Thread *thread = threadMake(&queue, twoTurns, &tag, "a-name-longer-than-fifteen");
    REQUIRE(thread != nullptr);
    CHECK_EQUAL(strlen(thread->name), THREAD_NAME_SIZE - 1);
    CHECK(strncmp(thread->name, "a-name-longer-t", THREAD_NAME_SIZE) == 0);
    runQueueAdd(&queue, thread);
    runUntilAllExit();
}

TEST(noStackMeansNoThread) {
    setUp();
    memory.failStack = true;
    int tag = 1;
    CHECK_EQUAL(make(&tag), nullptr);
    CHECK_EQUAL(memory.threadsMade, 0);
}

TEST(noThreadGivesItsStackBack) {
    setUp();
    memory.failThread = true;
    int tag = 1;
    CHECK_EQUAL(make(&tag), nullptr);
    CHECK_EQUAL(memory.stacksMade, 1);
    // Back to the cache, not lost.
    CHECK_EQUAL(queue.cachedCount + memory.stacksFreed, 1);
}
