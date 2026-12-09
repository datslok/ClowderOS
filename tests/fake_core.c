// The scheduler tests' cores (tests/fake_core.h).
#include "fake_core.h"

#include "arch/interrupt_flag.h"
#include "arch/preempt.h"
#include "fake_preempt.h"

#include <stdlib.h>

static thread_local struct FakeCore *here;

static void *allocateStack(void *context) {
    struct FakeCore *core = context;
    if (core->failStack) {
        return nullptr;
    }
    core->stacksMade++;
    return calloc(1, KERNEL_STACK_SIZE);
}

static void freeStack(void *context, void *stack) {
    struct FakeCore *core = context;
    core->stacksFreed++;
    free(stack);
}

static struct Thread *allocateThread(void *context) {
    struct FakeCore *core = context;
    if (core->failThread) {
        return nullptr;
    }
    core->threadsMade++;
    return calloc(1, sizeof(struct Thread));
}

static void freeThread(void *context, struct Thread *thread) {
    struct FakeCore *core = context;
    core->threadsFreed++;
    free(thread);
}

static void exiting(void *context, struct Thread *thread) {
    struct FakeCore *core = context;
    __atomic_add_fetch(&core->exits, 1, __ATOMIC_RELAXED);
    __atomic_store_n(&core->exitingLast, thread, __ATOMIC_RELAXED);
}

static void stackCorrupted(void *context, struct Thread *thread) {
    struct FakeCore *core = context;
    core->corrupted = thread;
    // Repaired, as the kernel would have panicked: the test goes on.
    *(uint64_t *)thread->stack = STACK_END_MAGIC;
}

static void referenceBroken(void *context, struct Thread *thread, const char *problem) {
    struct FakeCore *core = context;
    core->brokenReference = thread;
    core->brokenProblem = problem;
}

static void schedulingWhileAtomic(void *context, struct Thread *thread, uint64_t count) {
    struct FakeCore *core = context;
    core->atomicThread = thread;
    core->atomicCount = count;
}

static void running(void *context, struct Thread *thread) {
    struct FakeCore *core = context;
    core->runningLast = thread;
    core->runningCount++;
}

static void loadSpace(void *context, struct AddressSpace *space, uint64_t) {
    struct FakeCore *core = context;
    core->spaceLoadedLast = space;
    core->spaceLoads++;
}

static void loadKernelTables(void *context, uint64_t root) {
    struct FakeCore *core = context;
    core->kernelRootLoaded = root;
    core->kernelLoads++;
}

static void saveFpu(void *context, struct Thread *thread) {
    struct FakeCore *core = context;
    core->fpuSavedLast = thread;
    core->fpuSaves++;
}

static void saveSegments(void *context, struct Thread *thread) {
    struct FakeCore *core = context;
    core->segmentsSavedLast = thread;
    core->segmentSaves++;
}

static void loadSegments(void *context, struct Thread *thread) {
    struct FakeCore *core = context;
    core->segmentsLoadedLast = thread;
    core->segmentLoads++;
}

static void dropGuesses(void *context) {
    ((struct FakeCore *)context)->guessDrops++;
}

static void applyWishes(void *context, const struct SpeculationWishes *wishes) {
    struct FakeCore *core = context;
    core->wishesLast = *wishes;
    core->wishesApplied++;
}

static uint64_t now(void *context) {
    return __atomic_load_n(&((struct FakeCore *)context)->nowNs, __ATOMIC_RELAXED);
}

// 2 cycles a nanosecond.
static uint64_t tsc(void *context) {
    return now(context) * 2;
}

static uint64_t tscSpan(void *, uint64_t cycles) {
    return cycles / 2;
}

static void armSlice(void *context, uint64_t) {
    ((struct FakeCore *)context)->arms++;
}

static void disarmSlice(void *context) {
    ((struct FakeCore *)context)->disarms++;
}

static void kick(void *context, struct RunQueue *) {
    struct FakeCore *core = context;
    __atomic_add_fetch(&core->kicksSent, 1, __ATOMIC_RELAXED);
    __atomic_store_n(&core->kicksPending, 1, __ATOMIC_RELEASE);
}

static void preempt(void *) {
    threadPreempt();
}

static void preemptIrq(void *) {
    threadPreemptIrq();
}

static thread_local struct RunQueue *queueHere;

struct RunQueue *runQueueThisCore(void) {
    return queueHere != nullptr ? queueHere : &here->queue;
}

struct Thread *currentThread(void) {
    return runQueueThisCore()->current;
}

void fakeCoreUseQueue(struct RunQueue *queue) {
    queueHere = queue;
}

struct FakeCore *fakeCoreHere(void) {
    return here;
}

void fakeCoreStart(struct FakeCore *core, uint64_t baseSlice, uint64_t nowNs) {
    *core = (struct FakeCore){.nowNs = nowNs};
    threadAdopt(&core->idle, "idle", core->idleStack);
    runQueueInit(&core->queue, &core->idle,
                 (struct RunQueueHooks){
                     .allocateStack = allocateStack,
                     .freeStack = freeStack,
                     .allocateThread = allocateThread,
                     .freeThread = freeThread,
                     .exiting = exiting,
                     .stackCorrupted = stackCorrupted,
                     .referenceBroken = referenceBroken,
                     .schedulingWhileAtomic = schedulingWhileAtomic,
                     .running = running,
                     .loadSpace = loadSpace,
                     .loadKernelTables = loadKernelTables,
                     .saveFpu = saveFpu,
                     .saveSegments = saveSegments,
                     .loadSegments = loadSegments,
                     .dropGuesses = dropGuesses,
                     .applyWishes = applyWishes,
                     .now = now,
                     .tsc = tsc,
                     .tscSpan = tscSpan,
                     .armSlice = armSlice,
                     .disarmSlice = disarmSlice,
                     .kick = kick,
                     .context = core,
                 },
                 baseSlice);
    here = core;
    queueHere = nullptr;
    fakeInterruptsOn = true;
    fakePreemptCount = PREEMPT_ENABLED;
    fakePreempt = (struct FakePreempt){.schedule = preempt, .scheduleIrq = preemptIrq};
}

// An interrupt on this core around handle: in a hard interrupt, out again, the switch if due on the return.
static void interrupt(void (*handle)(struct RunQueue *queue)) {
    bool wasOn = fakeInterruptsOn;
    fakeInterruptsOn = false;
    preemptCountAdd(HARDIRQ_OFFSET);
    handle(&here->queue);
    preemptCountAdd(-HARDIRQ_OFFSET);
    preemptOnInterruptReturn(wasOn ? CPU_FLAGS_INTERRUPTS : 0);
    fakeInterruptsOn = wasOn;
}

bool fakeCoreTakeKick(void) {
    if (__atomic_exchange_n(&here->kicksPending, 0, __ATOMIC_ACQUIRE) == 0) {
        return false;
    }
    interrupt(runQueueKicked);
    return true;
}

void fakeCoreTimerInterrupt(void) {
    interrupt(runQueueSliceExpired);
}
