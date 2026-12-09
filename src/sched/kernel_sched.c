// The kernel's threads on each core's run queue (sched/kernel_sched.h).
#include "sched/kernel_sched.h"

#include "arch/cpu.h"
#include "arch/fpu.h"
#include "arch/interrupt_flag.h"
#include "arch/pcid.h"
#include "arch/per_core.h"
#include "arch/preempt.h"
#include "arch/syscall.h"
#include "irq/apic.h"
#include "irq/exceptions.h"
#include "irq/vectors.h"
#include "lib/bitmap.h"
#include "lib/format.h"
#include "log/log.h"
#include "log/panic.h"
#include "mm/slab.h"
#include "mm/vmalloc.h"
#include "sched/kernel_wishes.h"
#include "sched/nohz.h"
#include "sched/place.h"
#include "sched/thread_id.h"
#include "smp/cores.h"
#include "smp/kernel_call.h"
#include "smp/kernel_stop.h"
#include "smp/wake.h"
#include "time/kernel_clock.h"
#include "time/kernel_timer.h"

PER_CORE static struct RunQueue runQueue;
PER_CORE static struct Thread idleThread;
PER_CORE static struct TimerEvent sliceTimer;

static void *allocateIdNode(void) {
    return kzalloc(sizeof(struct IdNode), GFP_KERNEL);
}

static void freeIdNode(struct IdNode *node) {
    kfree(node);
}

// Every thread's ID, Linux's init_pid_ns; its end set with the cores' count.
static struct ThreadIds threadIds = {.allocateNode = allocateIdNode, .freeNode = freeIdNode};

// Each core's queue by number, Linux's cpu_rq: possible entries, from the boot core's start.
static struct RunQueue **runQueues;

// Which cores share a core and a cache, and each one's queue, once every core is up (schedStartCores).
static struct SchedCores cores;

// sched_base_slice_ns=, 0 when not given. Linux has no boot word for it, only its debugfs base_slice_ns, a value
// used as written; this one, from 100 us to 100 ms (Linux's bounds on a thread's own slice), is used so too.
static int baseSliceSet;

static const struct Setting SCHED_SETTINGS[] = {
    {.name = "sched_base_slice_ns",
     .type = SETTING_INTEGER,
     .variable = &baseSliceSet,
     .minimum = SLICE_MIN_NS,
     .maximum = SLICE_MAX_NS},
};

const struct SettingsTable schedSettings = SETTINGS_TABLE(SCHED_SETTINGS);

static void *allocateStack(void *) {
    return vzalloc(KERNEL_STACK_SIZE);
}

static void freeStack(void *, void *stack) {
    vfree(stack);
}

static struct Thread *allocateThread(void *) {
    return kzalloc(sizeof(struct Thread), GFP_KERNEL);
}

// Its vector registers' area with it, as Linux's fpu goes with its task_struct.
static void freeThread(void *, struct Thread *thread) {
    kfree(thread->fpu.area);
    kfree(thread);
}

static void saveFpu(void *, struct Thread *thread) {
    fpuSave(&fpuKernel, thread->fpu.area);
}

static void saveSegments(void *, struct Thread *thread) {
    segmentsSave(&thread->segments);
}

static void loadSegments(void *, struct Thread *thread) {
    segmentsLoad(&thread->segments);
}

static void dropGuesses(void *) {
    wishesDropGuesses();
}

static void applyWishes(void *, const struct SpeculationWishes *wishes) {
    wishesApply(wishes);
}

static void loadSpace(void *, struct AddressSpace *space, uint64_t generation) {
    pcidLoad(&pcidCpu, THIS_CORE_POINTER(pcidCore), space->root, space->id, generation);
}

static void loadKernelTables(void *, uint64_t root) {
    pcidLoad(&pcidCpu, THIS_CORE_POINTER(pcidCore), root, PCID_KERNEL_TABLES, 0);
}

static void leaveSpaceHere(void *space) {
    runQueueLeaveSpace(runQueueThisCore(), space);
}

void schedLeaveSpace(struct AddressSpace *space) {
    uint64_t flags = cpuInterruptsSave();
    leaveSpaceHere(space);
    cpuInterruptsRestore(flags);
    // A space no other core loaded, as most are on a quiet machine, asks none.
    if (bitmapEmpty(space->cores, smpCores.possible)) {
        return;
    }
    if (!smpCallCores(space->cores, leaveSpaceHere, space)) {
        panic("address space %llu freed with interrupts off", (unsigned long long)space->id);
    }
}

struct TablesFreed {
    struct AddressSpace *space;
    uint64_t generation;
};

static void tablesFreedHere(void *argument) {
    const struct TablesFreed *freed = argument;
    runQueueTablesFreed(runQueueThisCore(), freed->space, freed->generation);
}

// Preemption off, so this core's mark is this core's.
void schedTablesFreed(struct AddressSpace *space, uint64_t generation) {
    preemptDisable();
    size_t marked = bitmapCount(space->cores, smpCores.possible);
    if (marked > (size_t)bitmapTest(space->cores, thisCoreNumber())) {
        struct TablesFreed freed = {.space = space, .generation = generation};
        if (!smpCallCores(space->cores, tablesFreedHere, &freed)) {
            panic("address space %llu: tables freed with interrupts off", (unsigned long long)space->id);
        }
    }
    preemptEnable();
}

// Linux's release_task, at once, as no parent waits for a thread yet.
static void exiting(void *, struct Thread *thread) {
    threadIdRelease(&threadIds, thread->id);
}

// Linux's words, from schedule_debug.
static void stackCorrupted(void *, struct Thread *thread) {
    panic("corrupted stack end detected inside scheduler (%s)", thread->name);
}

// Linux's refcount_warn_saturate, its WARN_ONCE: the first misuse logged, the thread leaked.
static void referenceBroken(void *, struct Thread *thread, const char *problem) {
    static bool warned;
    if (!__atomic_exchange_n(&warned, true, __ATOMIC_RELAXED)) {
        logWarning("refcount_t: %s (thread %s)", problem, thread->name);
    }
}

// Linux's __schedule_bug, its "BUG: scheduling while atomic: comm/pid/count".
static void schedulingWhileAtomic(void *, struct Thread *thread, uint64_t count) {
    panic("scheduling while atomic: %s/%u/0x%08llx", thread->name, thread->id, (unsigned long long)count);
}

// The stack's guard watched, and the stack entries from user mode land on (Linux's __switch_to writing
// cpu_current_top_of_stack; RSP0 too, as FreeBSD, unless page-table isolation's entry stack is there).
static void running(void *, struct Thread *thread) {
    uintptr_t top = (uintptr_t)thread->stack + KERNEL_STACK_SIZE;
    exceptionsWatchTask((uintptr_t)thread->stack, top);
    syscallSetStack(top);
}

static uint64_t now(void *) {
    return clockNow();
}

static uint64_t tsc(void *) {
    return clockTsc();
}

static uint64_t tscSpan(void *, uint64_t cycles) {
    return clockTscSpan(cycles);
}

static void sliceExpire(struct TimerEvent *, uint64_t) {
    runQueueSliceExpired(THIS_CORE_POINTER(runQueue));
}

static void armSlice(void *, uint64_t deadlineNs) {
    timerArm(THIS_CORE_POINTER(sliceTimer), deadlineNs);
}

static void disarmSlice(void *) {
    timerDisarm(THIS_CORE_POINTER(sliceTimer));
}

// The context is the queue's core number.
static void kick(void *context, struct RunQueue *) {
    apicSendIpi(smpCoresKnown().apicIds[(uintptr_t)context], VECTOR_RESCHEDULE);
}

// Linux's sysvec_reschedule_ipi: the EOI first, so a kick sent while the list is taken has its own interrupt come.
static void kickInterrupt(struct InterruptFrame *) {
    apicEoi();
    runQueueKicked(THIS_CORE_POINTER(runQueue));
}

// The boot core's first: the table of queues, the kick's vector and the threads' IDs, shared by every core.
static void startTable(void) {
    threadIds.end = threadIdsEnd(smpCores.possible);
    runQueues = kzalloc(smpCores.possible * sizeof(*runQueues), GFP_KERNEL);
    if (runQueues == nullptr) {
        panic("sched: no memory for %u cores' run queues", smpCores.possible);
    }
    irqSetHandler(VECTOR_RESCHEDULE, kickInterrupt);
}

// EEVDF's base slice scales with the cores the boot starts, as Linux's with those online once all are up.
void schedStartCore(void) {
    uintptr_t top = exceptionsStackTop((uintptr_t)__builtin_frame_address(0));
    if (top == 0) {
        panic("sched: this core's stack is not watched");
    }
    unsigned core = thisCoreNumber();
    if (core == 0) {
        startTable();
    }
    char name[THREAD_NAME_SIZE];
    formatText(name, sizeof(name), "swapper/%u", core);
    struct Thread *idle = THIS_CORE_POINTER(idleThread);
    threadAdopt(idle, name, (void *)(top - KERNEL_STACK_SIZE));
    *THIS_CORE_POINTER(sliceTimer) = (struct TimerEvent){.expire = sliceExpire};
    struct RunQueue *queue = THIS_CORE_POINTER(runQueue);
    runQueueInit(queue, idle,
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
                     .context = (void *)(uintptr_t)core,
                 },
                 fairBaseSlice(smpCores.started, (uint64_t)baseSliceSet));
    queue->number = core;
    queue->guesses.mode = guessesMode(speculationDefences.ibpb);
    __atomic_store_n(&runQueues[core], queue, __ATOMIC_RELEASE);
}

static void *allocateTopology(void *, size_t size) {
    return kzalloc(size, GFP_KERNEL);
}

// Linux's sched_init_smp: each online core's place from its APIC ID and cache ID, the maps built, each queue told its
// cache. Every core is idle yet, so a wake reading the old ID only takes the other path for a while.
void schedStartCores(void) {
    struct SmpCoresKnown known = smpCoresKnown();
    unsigned possible = smpCores.possible;
    struct SchedPlace *places = kzalloc(possible * sizeof(*places), GFP_KERNEL);
    if (places == nullptr) {
        panic("sched: no memory for %u cores' topology", possible);
    }
    // Without the stop's room (known.possible 0) only the boot core is known: it alone is placed.
    for (unsigned number = 0; number < possible; number++) {
        bool online = known.possible != 0 ? bitmapTest(known.online, number) : number == 0;
        uint32_t apicId = known.possible != 0 ? known.apicIds[number] : 0;
        places[number] = (struct SchedPlace){
            .core = topologyUnit(smpTopology(), TOPOLOGY_CORE, apicId),
            .cache = smpCacheId(number),
            .online = online,
        };
    }
    bool built = schedTopologyBuild(&cores.topology, places, possible, allocateTopology, nullptr);
    kfree(places);
    if (!built) {
        panic("sched: no memory for %u cores' topology", possible);
    }
    wishesStartCores(&cores.topology, possible);
    cores.queues = runQueues;
    cores.balanceMasks = kzalloc(possible * bitmapWords(possible) * sizeof(uint64_t), GFP_KERNEL);
    cores.idleCores = kzalloc(bitmapWords(possible) * sizeof(uint64_t), GFP_KERNEL);
    if (cores.balanceMasks == nullptr || cores.idleCores == nullptr) {
        panic("sched: no memory for %u cores' balance masks", possible);
    }
    unsigned cacheCount = 0;
    unsigned coreCount = 0;
    for (unsigned number = 0; number < possible; number++) {
        struct RunQueue *queue = __atomic_load_n(&runQueues[number], __ATOMIC_ACQUIRE);
        const struct SchedCache *cache = cores.topology.caches[number];
        if (cache == nullptr || queue == nullptr) {
            continue;
        }
        __atomic_store_n(&queue->cacheId, cache->id, __ATOMIC_RELAXED);
        // Every core idle yet, so each starts in the idle map, as Linux's idle loops mark theirs once their domains
        // are attached: a core that never ran a thread would otherwise never be marked, nor kicked. Its own fields,
        // set before it can read them: nothing reads them until the cores are published below.
        queue->balance.idleMarked = true;
        bitmapSet(cores.idleCores, number);
        // Release: a wake reading the cores sees them built.
        __atomic_store_n(&queue->cores, &cores, __ATOMIC_RELEASE);
        cacheCount += bitmapNext(cache->cores, possible, 0) == number;
        coreCount += bitmapNext(cores.topology.siblings[number], possible, 0) == number;
    }
    logInfo("sched: %u CPUs online; cores: %u, last-level caches: %u", smpOnlineCount(), coreCount, cacheCount);
}

uint64_t schedBaseSlice(void) {
    return THIS_CORE_POINTER(runQueue)->fair.baseSlice;
}

struct RunQueue *runQueueThisCore(void) {
    return THIS_CORE_POINTER(runQueue);
}

struct Thread *currentThread(void) {
    return THIS_CORE(runQueue).current;
}

// A thread with its ID, taken first, as it is the easier given back.
static struct Thread *makeWithId(struct RunQueue *queue, ThreadFunction *function, void *argument, const char *name) {
    uint32_t id;
    if (threadIdTake(&threadIds, &id) != 0) {
        return nullptr;
    }
    struct Thread *thread = threadMake(queue, function, argument, name);
    if (thread == nullptr) {
        threadIdRelease(&threadIds, id);
        return nullptr;
    }
    thread->id = id;
    return thread;
}

struct Thread *threadCreate(ThreadFunction *function, void *argument, const char *name) {
    return makeWithId(THIS_CORE_POINTER(runQueue), function, argument, name);
}

struct Thread *threadCreateOn(unsigned core, ThreadFunction *function, void *argument, const char *name) {
    struct RunQueue *queue = core < smpCores.possible ? __atomic_load_n(&runQueues[core], __ATOMIC_ACQUIRE) : nullptr;
    struct Thread *thread = queue != nullptr ? makeWithId(queue, function, argument, name) : nullptr;
    // Linux's kthread_create_on_cpu binds it there.
    if (thread != nullptr) {
        thread->pinned = true;
    }
    return thread;
}

struct Thread *threadFind(uint32_t id) {
    return threadIdFind(&threadIds, id);
}

void threadWakeNew(struct Thread *thread) {
    threadIdPublish(&threadIds, thread);
    runQueueAdd(thread->queue, thread);
}

void schedIdle(void) {
    nohzIdle(THIS_CORE_POINTER(runQueue));
}

bool schedOnlyIdle(void) {
    return runQueueOnlyIdle(THIS_CORE_POINTER(runQueue));
}

bool schedIdleOn(unsigned core) {
    return schedCoreIdle(&cores, core);
}

bool schedSliceArmed(void) {
    return THIS_CORE_POINTER(runQueue)->sliceArmed;
}

uint64_t schedGuessDrops(unsigned core) {
    struct RunQueue *queue = core < smpCores.possible ? __atomic_load_n(&runQueues[core], __ATOMIC_ACQUIRE) : nullptr;
    return queue != nullptr ? __atomic_load_n(&queue->guesses.drops, __ATOMIC_RELAXED) : 0;
}

struct RunQueueWakes schedWakes(unsigned core) {
    struct RunQueue *queue = core < smpCores.possible ? __atomic_load_n(&runQueues[core], __ATOMIC_ACQUIRE) : nullptr;
    if (queue == nullptr) {
        return (struct RunQueueWakes){};
    }
    return (struct RunQueueWakes){
        .local = __atomic_load_n(&queue->wakes.local, __ATOMIC_RELAXED),
        .remote = __atomic_load_n(&queue->wakes.remote, __ATOMIC_RELAXED),
        .listed = __atomic_load_n(&queue->wakes.listed, __ATOMIC_RELAXED),
    };
}

void preemptSchedule(void) {
    threadPreempt();
}

void preemptScheduleIrq(void) {
    threadPreemptIrq();
}
