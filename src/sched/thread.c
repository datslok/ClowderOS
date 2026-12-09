// Kernel threads on each core and the scheduler choosing among them (sched/thread.h); each function names the Linux
// one it follows, from kernel/sched/core.c and fair.c.
#include "sched/thread.h"

#include "arch/cpu.h"
#include "arch/interrupt_flag.h"
#include "arch/preempt.h"
#include "arch/switch.h"
#include "lib/bitmap.h"
#include "lib/memory.h"
#include "sched/balance.h"
#include "sched/nohz.h"
#include "sched/place.h"

static void copyName(struct Thread *thread, const char *name) {
    size_t length = 0;
    while (length < THREAD_NAME_SIZE - 1 && name[length] != '\0') {
        thread->name[length] = name[length];
        length++;
    }
    thread->name[length] = '\0';
}

static void markStackEnd(void *stack) {
    *(uint64_t *)stack = STACK_END_MAGIC;
}

static struct Thread *threadOf(struct FairEntity *entity) {
    return (struct Thread *)((char *)entity - offsetof(struct Thread, fair));
}

static struct Thread *threadOfWake(struct LockFreeNode *node) {
    return (struct Thread *)((char *)node - offsetof(struct Thread, wakeNode));
}

static uint64_t timeNow(const struct RunQueue *queue) {
    return queue->hooks.now(queue->hooks.context);
}

static unsigned stateOf(const struct Thread *thread) {
    return __atomic_load_n(&thread->state, __ATOMIC_RELAXED);
}

static void setState(struct Thread *thread, unsigned state) {
    __atomic_store_n(&thread->state, state, __ATOMIC_RELAXED);
}

static void countWake(uint64_t *counter) {
    __atomic_add_fetch(counter, 1, __ATOMIC_RELAXED);
}

void threadAdopt(struct Thread *thread, const char *name, void *stack) {
    *thread = (struct Thread){.stack = stack, .state = THREAD_RUNNING, .onCore = true, .pinned = true};
    refcountInit(&thread->references, 1);
    copyName(thread, name);
    markStackEnd(stack);
}

void runQueueInit(struct RunQueue *queue, struct Thread *idle, struct RunQueueHooks hooks, uint64_t baseSlice) {
    *queue = (struct RunQueue){.current = idle, .idle = idle, .hooks = hooks};
    fairQueueInit(&queue->fair, baseSlice);
    idle->queue = queue;
    balanceInit(queue);
}

// A stack from this core's cache, cleared as Linux clears a reused one, else a new one by this core's hooks. Only
// this core's preemption guards its cache, as Linux's cached_stacks, so it is read with preemption held off and never
// another core's: a thread made for another core takes the maker's stack, as Linux's fork.
static void *takeStack(struct RunQueue **maker) {
    preemptDisable();
    struct RunQueue *queue = runQueueThisCore();
    void *stack = queue->cachedCount != 0 ? queue->cachedStacks[--queue->cachedCount] : nullptr;
    preemptEnable();
    *maker = queue;
    if (stack == nullptr) {
        return queue->hooks.allocateStack(queue->hooks.context);
    }
    memset(stack, 0, KERNEL_STACK_SIZE);
    return stack;
}

// Into this core's cache, as takeStack, else freed.
static void giveStack(void *stack) {
    preemptDisable();
    struct RunQueue *queue = runQueueThisCore();
    bool cached = queue->cachedCount < STACK_CACHE_SIZE;
    if (cached) {
        queue->cachedStacks[queue->cachedCount++] = stack;
    }
    preemptEnable();
    if (!cached) {
        queue->hooks.freeStack(queue->hooks.context, stack);
    }
}

[[noreturn, gnu::sysv_abi]] static void threadStart(void *from, void *argument);

struct Thread *threadMake(struct RunQueue *queue, ThreadFunction *function, void *argument, const char *name) {
    struct RunQueue *maker;
    void *stack = takeStack(&maker);
    if (stack == nullptr) {
        return nullptr;
    }
    struct Thread *thread = maker->hooks.allocateThread(maker->hooks.context);
    if (thread == nullptr) {
        giveStack(stack);
        return nullptr;
    }
    *thread = (struct Thread){
        .stack = stack,
        .state = THREAD_NEW,
        .queue = queue,
        .recentCore = queue->number,
        .function = function,
        .argument = argument,
    };
    refcountInit(&thread->references, 1);
    fairEntityInit(&thread->fair, 0);
    copyName(thread, name);
    markStackEnd(stack);
    // Below the room for its user frame, as Linux starts a thread's kernel stack below its pt_regs.
    thread->stackPointer = archSwitchFrameInit((uintptr_t)threadUserFrame(thread), threadStart, thread);
    return thread;
}

// Linux's hrtick_start_fair, the lock held, on the queue's own core: the running thread's timer for when its v reaches
// its deadline, only while another thread waits. Unlike Linux's, disarmed as soon as none does, so a core left with
// one thread takes no interrupt at all.
static void setSliceTimer(struct RunQueue *queue, uint64_t now) {
    struct Thread *current = queue->current;
    if (current == queue->idle || queue->fair.queued <= 1) {
        if (queue->sliceArmed) {
            queue->hooks.disarmSlice(queue->hooks.context);
            queue->sliceArmed = false;
        }
        return;
    }
    const struct FairEntity *entity = &current->fair;
    int64_t ahead = (int64_t)(entity->deadline - entity->vruntime);
    if (ahead < 0) {
        setNeedResched();
        return;
    }
    // Virtual time back to real: x weight / 1024. Below 2^37 x 2^17, as a slice is at most 100 ms.
    uint64_t delay = (uint64_t)ahead * entity->weight / NICE_0_WEIGHT;
    delay = delay > SLICE_TIMER_MIN_NS ? delay : SLICE_TIMER_MIN_NS;
    uint64_t deadline = now + delay;
    uint64_t moved =
        deadline > queue->sliceDeadline ? deadline - queue->sliceDeadline : queue->sliceDeadline - deadline;
    if (queue->sliceArmed && moved <= SLICE_TIMER_SLACK_NS) {
        return;
    }
    queue->hooks.armSlice(queue->hooks.context, deadline);
    queue->sliceArmed = true;
    queue->sliceDeadline = deadline;
}

void runQueueKick(struct RunQueue *queue, uint32_t what) {
    uint32_t before = __atomic_fetch_or(&queue->kicks, what, __ATOMIC_RELEASE);
    if ((before & what) != what) {
        queue->hooks.kick(queue->hooks.context, queue);
    }
}

// Linux's resched_curr: on this core the reschedule bit; another's is asked by its interrupt.
static void reschedule(struct RunQueue *queue) {
    if (queue == runQueueThisCore()) {
        setNeedResched();
    } else {
        runQueueKick(queue, RUN_QUEUE_KICK_RESCHED);
    }
}

// Linux's hrtick_update after a thread joins, the lock held: a running thread now sharing the core is timed; another
// core arms its own timer.
static void timeSharedSlice(struct RunQueue *queue, uint64_t now) {
    if (queue->current == queue->idle || queue->sliceArmed || queue->fair.queued <= 1) {
        return;
    }
    if (queue == runQueueThisCore()) {
        setSliceTimer(queue, now);
    } else {
        runQueueKick(queue, RUN_QUEUE_KICK_SLICE);
    }
}

// Linux's wakeup_preempt: the idle thread gives way to any thread; a running one when EEVDF says.
static void wakeupPreempt(struct RunQueue *queue, struct Thread *thread, bool isNew, uint64_t now) {
    if (queue->current == queue->idle || fairWakeupPreempt(&queue->fair, &thread->fair, isNew, now)) {
        reschedule(queue);
    }
}

// Linux's ttwu_do_activate, and wake_up_new_task's activation (isNew), the queue's lock held: queued, the running
// thread preempted if it should be, then marked running.
static void activate(struct RunQueue *queue, struct Thread *thread, bool isNew) {
    uint64_t now = timeNow(queue);
    fairEnqueue(&queue->fair, &thread->fair, isNew, now);
    if (queue->fair.queued == 2) {
        balanceQueuedSecond(queue);
    }
    wakeupPreempt(queue, thread, isNew, now);
    setState(thread, THREAD_RUNNING);
    timeSharedSlice(queue, now);
}

void runQueueAttach(struct RunQueue *queue, struct Thread *thread) {
    uint64_t now = timeNow(queue);
    if (queue->fair.queued == 2) {
        balanceQueuedSecond(queue);
    }
    wakeupPreempt(queue, thread, false, now);
    timeSharedSlice(queue, now);
}

void runQueueAdd(struct RunQueue *queue, struct Thread *thread) {
    uint64_t flags = spinLockIrqSave(&queue->lock);
    thread->queue = queue;
    activate(queue, thread, true);
    spinUnlockIrqRestore(&queue->lock, flags);
}

bool runQueueOnlyIdle(const struct RunQueue *queue) {
    return queue->fair.queued == 0 && queue->current == queue->idle;
}

// Linux's pick_next_task and put_prev_set_next_task: the fair class's choice; none, a pull from a busier core
// (sched_balance_newidle, which lets the lock go and so moves now on); else the idle thread. A thread picked again
// stays as it is, as Linux's same-task repick; another is marked on the core before the switch (prepare_task).
static struct Thread *pickNext(struct RunQueue *queue, uint64_t *now) {
    struct Thread *previous = queue->current;
    struct FairEntity *picked = fairPick(&queue->fair, *now);
    if (picked == nullptr && balanceNewIdle(queue)) {
        *now = timeNow(queue);
        picked = fairPick(&queue->fair, *now);
    }
    struct Thread *next = picked != nullptr ? threadOf(picked) : queue->idle;
    if (next == previous) {
        return next;
    }
    if (previous == queue->idle) {
        // Linux's put_prev_task_idle.
        balanceIdleEnds(queue, *now);
    } else {
        fairPutPrevious(&queue->fair, *now);
    }
    if (next != queue->idle) {
        fairSetNext(&queue->fair, &next->fair, *now);
    }
    __atomic_store_n(&next->onCore, true, __ATOMIC_RELAXED);
    // Atomic: other cores' placement reads it without the lock.
    __atomic_store_n(&queue->current, next, __ATOMIC_RELAXED);
    if (next == queue->idle) {
        // Linux's set_next_task_idle and its update_idle_core; its nohz_balance_enter_idle, as no idle core has a tick.
        placeCoreIdle(queue);
        nohzEnterIdle(queue);
    }
    return next;
}

// What a switch leaves for the next thread to let go once the queue's lock is: the thread that exited, the address
// space the core no longer has loaded.
struct SwitchLeftovers {
    struct Thread *dead;
    struct AddressSpace *dropped;
};

// Once on the next thread's stack, the lock still held: the thread switched away from let go (Linux's finish_task),
// this one's stack watched, and what the switch left taken, let go by letGo once the lock is.
static struct SwitchLeftovers finishSwitch(struct RunQueue *queue, struct Thread *from) {
    __atomic_store_n(&from->onCore, false, __ATOMIC_RELEASE);
    queue->hooks.running(queue->hooks.context, queue->current);
    struct SwitchLeftovers leftovers = {.dead = queue->dead, .dropped = queue->droppedSpace};
    queue->dead = nullptr;
    queue->droppedSpace = nullptr;
    return leftovers;
}

// Linux's finish_task_switch after the lock: mmdrop_lazy_tlb, the space this core no longer holds, its last drop
// freeing it; put_task_stack, the dead thread's stack given back at once; put_task_struct_rcu_user, its own reference.
static void letGo(struct SwitchLeftovers leftovers) {
    if (leftovers.dropped != nullptr) {
        addressSpaceDrop(leftovers.dropped);
    }
    struct Thread *dead = leftovers.dead;
    if (dead == nullptr) {
        return;
    }
    giveStack(dead->stack);
    threadPut(dead);
}

void runQueueLeaveSpace(struct RunQueue *queue, struct AddressSpace *space) {
    bitmapClear(space->cores, queue->number);
    if (queue->loadedSpace != space) {
        return;
    }
    queue->hooks.loadKernelTables(queue->hooks.context, space->memory->kernelRoot);
    queue->loadedSpace = nullptr;
    addressSpaceDrop(space);
}

// A later flush may have loaded a newer generation already; then there is nothing left to flush.
void runQueueTablesFreed(struct RunQueue *queue, struct AddressSpace *space, uint64_t generation) {
    if (queue->loadedSpace != space || queue->current->space != space) {
        runQueueLeaveSpace(queue, space);
        return;
    }
    if (generation > queue->loadedGeneration) {
        queue->hooks.loadSpace(queue->hooks.context, space, generation);
        queue->loadedGeneration = generation;
    }
}

void threadSetSpace(struct Thread *thread, struct AddressSpace *space) {
    addressSpaceGet(space);
    thread->space = space;
}

// Linux's switch_fpu: a user thread's vector registers saved as it leaves, unless still to be loaded (it never got
// back to user mode since, so its area holds them) or dying (Linux's fpu__drop); then marked to load them on its way
// back, its core noted, as the core may still hold them then. Lock held, interrupts off.
static void saveFpu(struct RunQueue *queue, struct Thread *previous) {
    struct FpuState *fpu = &previous->fpu;
    if (fpu->area == nullptr || fpu->needLoad || stateOf(previous) == THREAD_DEAD) {
        return;
    }
    queue->hooks.saveFpu(queue->hooks.context, previous);
    fpu->lastCore = queue->number;
    fpu->needLoad = true;
}

// Only a thread that runs user code has vector registers; a kernel thread in a program's space has none.
static bool runsUserCode(const struct Thread *thread) {
    return thread->fpu.area != nullptr;
}

// Linux's save_fsgs and x86_fsgsbase_load, but for user threads alone: the kernel uses none of these registers, so a
// kernel thread leaves the last user thread's in place, and a switch to or from one costs half or nothing. A dying
// thread's are dropped. Lock held, interrupts off.
static void switchSegments(struct RunQueue *queue, struct Thread *previous, struct Thread *next) {
    if (runsUserCode(previous) && stateOf(previous) != THREAD_DEAD) {
        queue->hooks.saveSegments(queue->hooks.context, previous);
    }
    if (runsUserCode(next)) {
        queue->hooks.loadSegments(queue->hooks.context, next);
    }
}

static void dropGuesses(struct RunQueue *queue) {
    queue->guesses.drops++;
    queue->hooks.dropGuesses(queue->hooks.context);
}

// Linux's cond_mitigation and __switch_to_xtra. A kernel thread is steered by no program's guesses (the kernel has its
// own defences), so it drops none. Lock held, interrupts off.
static void switchWishes(struct RunQueue *queue, const struct Thread *previous, const struct Thread *next) {
    if (runsUserCode(next) && next->space != nullptr &&
        guessesMustDrop(&queue->guesses, next->space->id, next->wishes.guardBranches)) {
        dropGuesses(queue);
    }
    if (!wishesSame(&previous->wishes, &next->wishes)) {
        queue->hooks.applyWishes(queue->hooks.context, &next->wishes);
    }
}

// Interrupts off, so no switch comes between the thread's wishes and its core's registers.
void threadSetWishes(struct SpeculationWishes wishes, bool drop) {
    uint64_t flags = cpuInterruptsSave();
    struct RunQueue *queue = runQueueThisCore();
    struct Thread *thread = queue->current;
    bool same = wishesSame(&thread->wishes, &wishes);
    thread->wishes = wishes;
    if (!same) {
        queue->hooks.applyWishes(queue->hooks.context, &thread->wishes);
    }
    if (drop && queue->guesses.mode != GUESSES_KEPT) {
        // The core now runs a thread that asked, its guesses fresh.
        queue->guesses.guarded = true;
        queue->guesses.foreign = false;
        dropGuesses(queue);
    }
    cpuInterruptsRestore(flags);
}

// Linux's rseq_sched_switch_event: a fault on user memory cannot be taken here, so the way back does the work.
static void markRseq(struct Thread *previous) {
    if (previous->rseq.area != 0) {
        previous->rseq.switchedOut = true;
    }
}

// Linux's switch_mm_irqs_off, or enter_lazy_tlb for a kernel thread, which keeps what is loaded: next's space loaded
// unless the core has it, the core's reference moved to it, the old one left for after the switch. A space the core
// kept is loaded again when its generation moved since (Linux's tlb_gen check), as a fault elsewhere changed an entry
// this core's TLB may still hold. Lock held, interrupts off.
static void switchSpace(struct RunQueue *queue, struct Thread *next) {
    struct AddressSpace *space = next->space;
    if (space == nullptr) {
        return;
    }
    // Read before the load, so a change after it is seen at the next switch.
    uint64_t generation = __atomic_load_n(&space->tlbGeneration, __ATOMIC_ACQUIRE);
    if (space == queue->loadedSpace) {
        if (generation != queue->loadedGeneration) {
            queue->hooks.loadSpace(queue->hooks.context, space, generation);
            queue->loadedGeneration = generation;
        }
        return;
    }
    addressSpaceGrab(space);
    // Tested first, as Linux's: the line is written only by a core's first load.
    if (!bitmapTest(space->cores, queue->number)) {
        bitmapSet(space->cores, queue->number);
    }
    queue->hooks.loadSpace(queue->hooks.context, space, generation);
    queue->droppedSpace = queue->loadedSpace;
    queue->loadedSpace = space;
    queue->loadedGeneration = generation;
}

static void reportReference(struct Thread *thread, enum RefcountResult result) {
    struct RunQueueHooks *hooks = &thread->queue->hooks;
    hooks->referenceBroken(hooks->context, thread, refcountProblem(result));
}

void threadGet(struct Thread *thread) {
    enum RefcountResult result = refcountGet(&thread->references);
    if (result != REFCOUNT_HELD) {
        reportReference(thread, result);
    }
}

// Freed by its own queue's hooks: a dead thread's queue no longer changes, and the hooks are the same on every core.
void threadPut(struct Thread *thread) {
    enum RefcountResult result = refcountPut(&thread->references);
    if (result == REFCOUNT_LAST) {
        if (thread->process != nullptr) {
            processPut(thread->process);
        }
        thread->queue->hooks.freeThread(thread->queue->hooks.context, thread);
    } else if (result != REFCOUNT_HELD) {
        reportReference(thread, result);
    }
}

// Linux's context_switch, the lock held and interrupts off; schedule_debug checks the stack end of the thread
// leaving. Returns, on this thread's stack once it runs again, what the switch into it left; queue becomes the
// queue of the core it runs on then, whose lock the switch into it holds: as Linux's finish_task_switch takes
// this_rq(), since a thread woken elsewhere resumes on another core than it left.
static struct SwitchLeftovers switchTo(struct RunQueue **queue, struct Thread *previous, struct Thread *next) {
    if (*(const uint64_t *)previous->stack != STACK_END_MAGIC) {
        (*queue)->hooks.stackCorrupted((*queue)->hooks.context, previous);
    }
    saveFpu(*queue, previous);
    markRseq(previous);
    switchSegments(*queue, previous, next);
    switchWishes(*queue, previous, next);
    switchSpace(*queue, next);
    struct Thread *from = archSwitchStacks(&previous->stackPointer, next->stackPointer, previous);
    *queue = runQueueThisCore();
    return finishSwitch(*queue, from);
}

// Linux's try_to_block_task, the lock held: a thread asleep leaves the queue, or stays queued, delayed, owing time.
// An exiting thread is never kept queued owing time (DEQUEUE_SPECIAL): taken off as a move, its deadline never read.
static void blockPrevious(struct RunQueue *queue, struct Thread *previous, unsigned state, uint64_t now) {
    if (state == THREAD_DEAD) {
        fairDequeue(&queue->fair, &previous->fair, false, now);
        queue->dead = previous;
        return;
    }
    fairDequeue(&queue->fair, &previous->fair, true, now);
}

// Linux's __schedule, preemption held off once by the caller: the running thread's time counted, one asleep or
// exited taken off the queue unless preempted (a preemption between setting a sleep state and calling here must not
// put the thread to sleep), the next picked and its slice timed. Interrupts off across the switch and restored after,
// each thread its own: the boot core's start runs as its idle thread with interrupts off, which Linux's (a thread of
// its own) never does.
static void schedule(struct RunQueue *queue, bool preempted) {
    uint64_t count = preemptCountValue();
    if (count != PREEMPT_OFFSET) {
        queue->hooks.schedulingWhileAtomic(queue->hooks.context, queue->current, count);
    }
    uint64_t flags = spinLockIrqSave(&queue->lock);
    // Linux's smp_mb__after_spinlock: the state below is read after the lock, pairing with a waker's barrier.
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    uint64_t now = timeNow(queue);
    struct Thread *previous = queue->current;
    unsigned state = stateOf(previous);
    uint64_t *switches = &previous->involuntarySwitches;
    if (state != THREAD_RUNNING && !preempted) {
        blockPrevious(queue, previous, state, now);
        switches = &previous->voluntarySwitches;
    }
    struct Thread *next = pickNext(queue, &now);
    clearNeedResched();
    setSliceTimer(queue, now);
    struct SwitchLeftovers leftovers = {};
    if (next != previous) {
        (*switches)++;
        leftovers = switchTo(&queue, previous, next);
    }
    spinUnlockIrqRestore(&queue->lock, flags);
    letGo(leftovers);
}

// Linux's schedule and preempt_schedule's loop: again while a reschedule is still wanted. The queue is this core's,
// looked up with preemption off.
static void scheduleWhileWanted(bool preempted) {
    do {
        preemptDisable();
        schedule(runQueueThisCore(), preempted);
        preemptEnableNoResched();
    } while (needResched());
}

void threadSchedule(void) {
    scheduleWhileWanted(false);
}

// Linux's do_sched_yield, on this core's queue (this_rq_lock_irq): looked up with preemption off, as a thread may
// move between cores while it can be preempted.
void threadYield(void) {
    preemptDisable();
    struct RunQueue *queue = runQueueThisCore();
    uint64_t flags = spinLockIrqSave(&queue->lock);
    if (queue->current != queue->idle) {
        fairYield(&queue->fair, timeNow(queue));
    }
    spinUnlockIrqRestore(&queue->lock, flags);
    preemptEnableNoResched();
    scheduleWhileWanted(false);
}

// Linux's exit_mm: the thread goes on as a kernel thread on the space this core keeps loaded (enter_lazy_tlb) and lets
// go of it, its last user's put freeing the memory. Moved meanwhile, it runs on whatever its new core has loaded.
static void exitSpace(struct Thread *thread) {
    struct AddressSpace *space = thread->space;
    if (space == nullptr) {
        return;
    }
    thread->space = nullptr;
    addressSpacePut(space);
}

// Linux's do_task_dead, on this core's queue, looked up with preemption off as threadYield's; the state under the
// wake lock, as its set_special_state.
void threadExit(void) {
    exitSpace(currentThread());
    // Any core's hooks: they are the same on each, and the thread may still move.
    const struct RunQueueHooks *hooks = &runQueueThisCore()->hooks;
    hooks->exiting(hooks->context, currentThread());
    preemptDisable();
    struct RunQueue *queue = runQueueThisCore();
    struct Thread *thread = queue->current;
    uint64_t flags = spinLockIrqSave(&thread->wakeLock);
    setState(thread, THREAD_DEAD);
    spinUnlockIrqRestore(&thread->wakeLock, flags);
    schedule(queue, false);
    __builtin_unreachable();
}

// Linux's hrtick and its queued task_tick: the timer was set for the slice's end, so the switch is asked for without
// checking further. Then, as Linux's sched_tick after the lock, the check for an idle core to kick: only a core with
// two threads or more has this timer, so only an overloaded core looks.
void runQueueSliceExpired(struct RunQueue *queue) {
    spinLock(&queue->lock);
    queue->sliceArmed = false;
    uint64_t now = timeNow(queue);
    if (queue->current != queue->idle) {
        fairUpdateCurrent(&queue->fair, now);
        setNeedResched();
    }
    spinUnlock(&queue->lock);
    nohzBalancerKick(queue, now);
}

// Linux's preemptible(): nothing holding preemption off, interrupts on.
void threadPreempt(void) {
    if (preemptCountValue() != 0 || !cpuInterruptsEnabled()) {
        return;
    }
    scheduleWhileWanted(true);
}

void threadPreemptIrq(void) {
    scheduleWhileWanted(true);
}

// A thread's queue, locked as Linux's __task_rq_lock, interrupts off: a pull (sched/balance.h) may move a queued
// thread meanwhile, writing its queue under both locks, so the queue read is checked again under the lock, and read
// again until it holds. Only a pull racing it shows it, no single-threaded test.
static struct RunQueue *lockQueueOf(const struct Thread *thread) {
    struct RunQueue *queue = __atomic_load_n(&thread->queue, __ATOMIC_RELAXED);
    spinLock(&queue->lock);
    while (__atomic_load_n(&thread->queue, __ATOMIC_RELAXED) != queue) {
        spinUnlock(&queue->lock);
        queue = __atomic_load_n(&thread->queue, __ATOMIC_RELAXED);
        spinLock(&queue->lock);
    }
    return queue;
}

// The switch a used-up slice asks for is left to the slice's timer, set for that moment.
static uint64_t runtimeLocked(struct RunQueue *queue, struct Thread *thread) {
    if (queue->fair.current == &thread->fair) {
        fairUpdateCurrent(&queue->fair, timeNow(queue));
    }
    return thread->fair.sumExecRuntime;
}

uint64_t threadRuntime(struct Thread *thread) {
    uint64_t flags = cpuInterruptsSave();
    struct RunQueue *queue = lockQueueOf(thread);
    uint64_t runtime = runtimeLocked(queue, thread);
    spinUnlock(&queue->lock);
    cpuInterruptsRestore(flags);
    return runtime;
}

// The user's part read first, so a thread that never left user mode has no more of it than it ran.
struct CpuTime threadCpuTime(struct Thread *thread) {
    uint64_t flags = cpuInterruptsSave();
    struct RunQueue *queue = lockQueueOf(thread);
    const struct RunQueueHooks *hooks = &queue->hooks;
    uint64_t cycles = userCyclesAt(&thread->userCycles, hooks->tsc(hooks->context));
    uint64_t userNs = hooks->tscSpan(hooks->context, cycles);
    cpuTimeSplit(&thread->toldTime, runtimeLocked(queue, thread), userNs);
    struct CpuTime time = thread->toldTime;
    spinUnlock(&queue->lock);
    cpuInterruptsRestore(flags);
    return time;
}

// Linux's ttwu_runnable: a thread still queued (delayed, or preempted before it slept) is only marked running, a
// delayed one taking its place again; false when it had left the queue after all. Interrupts off.
static bool wakeQueued(struct Thread *thread) {
    struct RunQueue *queue = lockQueueOf(thread);
    bool queued = thread->fair.onQueue;
    if (queued) {
        countWake(queue == runQueueThisCore() ? &queue->wakes.local : &queue->wakes.remote);
        uint64_t now = timeNow(queue);
        if (thread->fair.delayed) {
            fairEnqueue(&queue->fair, &thread->fair, false, now);
        }
        if (queue->current != thread) {
            wakeupPreempt(queue, thread, false, now);
        }
        setState(thread, THREAD_RUNNING);
    }
    spinUnlock(&queue->lock);
    return queued;
}

// Linux's ttwu_queue_cond: the wake list for a core that shares no cache with this one (its queue's lines stay there),
// or one idle or about to be (its own work, not the waker's); never this core.
static bool wakeListWanted(const struct RunQueue *here, const struct RunQueue *target) {
    // Atomic: set once every core is up (schedStartCores), while wakes may read it.
    if (__atomic_load_n(&here->cacheId, __ATOMIC_RELAXED) != __atomic_load_n(&target->cacheId, __ATOMIC_RELAXED)) {
        return true;
    }
    if (target == here) {
        return false;
    }
    return __atomic_load_n(&target->fair.queued, __ATOMIC_RELAXED) == 0;
}

// Linux's __ttwu_queue_wakelist: the first thread on an empty list kicks the core, which queues them all.
static void wakeByList(struct RunQueue *target, struct Thread *thread) {
    if (lockFreePush(&target->wakeList, &thread->wakeNode)) {
        target->hooks.kick(target->hooks.context, target);
    }
}

// Linux's ttwu_queue: by the wake list, or queued under the target's lock.
static void wakeQueue(struct RunQueue *here, struct RunQueue *target, struct Thread *thread) {
    if (wakeListWanted(here, target)) {
        wakeByList(target, thread);
        return;
    }
    spinLock(&target->lock);
    countWake(target == here ? &target->wakes.local : &target->wakes.remote);
    activate(target, thread, false);
    spinUnlock(&target->lock);
}

// Linux's try_to_wake_up, in its order and with its barriers; each step's reason is Linux's comment there.
bool threadWakeUp(struct Thread *thread, unsigned states) {
    preemptDisable();
    struct RunQueue *here = runQueueThisCore();
    bool woken = false;
    if (thread == here->current) {
        // Waking the running thread (an interrupt over its sleep's set-up): queued, on this core, so only its state.
        woken = (stateOf(thread) & states) != 0;
        if (woken) {
            setState(thread, THREAD_RUNNING);
        }
        preemptEnable();
        return woken;
    }
    uint64_t flags = spinLockIrqSave(&thread->wakeLock);
    // Pairs with the sleeper's threadSetState barrier: the condition was set before the state is read here.
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    woken = (stateOf(thread) & states) != 0;
    if (!woken) {
        goto unlock;
    }
    // The state before onQueue (smp_rmb): a sleep state seen means its queue's dequeue is what onQueue shows.
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (__atomic_load_n(&thread->fair.onQueue, __ATOMIC_RELAXED) && wakeQueued(thread)) {
        goto unlock;
    }
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    setState(thread, THREAD_WAKING);
    struct RunQueue *target = thread->queue;
    // Still switching away on its core: that core queues it itself, once off its stack, when its list fits.
    if (__atomic_load_n(&thread->onCore, __ATOMIC_ACQUIRE) && wakeListWanted(here, target)) {
        wakeByList(target, thread);
        goto unlock;
    }
    while (__atomic_load_n(&thread->onCore, __ATOMIC_ACQUIRE)) {
        cpuRelax();
    }
    // Linux's select_task_rq and set_task_cpu: off every queue and every core, the thread may move; its lag is kept
    // relative to its queue's V (sched/fair.h), so it carries over, and its load leaves the old queue's.
    uint64_t now = timeNow(here);
    target = placeWake(here, here->current, thread, now);
    if (target != thread->queue) {
        fairMoveAsleep(&thread->queue->fair, &thread->fair, now);
    }
    thread->queue = target;
    wakeQueue(here, target, thread);
unlock:
    spinUnlockIrqRestore(&thread->wakeLock, flags);
    preemptEnable();
    return woken;
}

// Linux's sched_ttwu_pending and scheduler_ipi, in the kick's interrupt: the threads on the wake list queued in the
// order woken, each once its old core is off its stack (always by now: that core is this one, out of its switch).
void runQueueKicked(struct RunQueue *queue) {
    struct LockFreeNode *node = lockFreeTakeAll(&queue->wakeList);
    uint32_t kicks = __atomic_exchange_n(&queue->kicks, 0, __ATOMIC_ACQUIRE);
    spinLock(&queue->lock);
    while (node != nullptr) {
        struct LockFreeNode *next = node->next;
        struct Thread *thread = threadOfWake(node);
        while (__atomic_load_n(&thread->onCore, __ATOMIC_ACQUIRE)) {
            cpuRelax();
        }
        countWake(&queue->wakes.listed);
        activate(queue, thread, false);
        node = next;
    }
    if ((kicks & RUN_QUEUE_KICK_RESCHED) != 0) {
        setNeedResched();
    }
    if ((kicks & RUN_QUEUE_KICK_SLICE) != 0) {
        setSliceTimer(queue, timeNow(queue));
    }
    if ((kicks & RUN_QUEUE_KICK_BALANCE) != 0) {
        nohzKicked(queue);
    }
    spinUnlock(&queue->lock);
}

// A new thread's first code on its own stack, Linux's schedule_tail: the lock and interrupts as the switch left them,
// preemption held off twice (PREEMPT_SWITCH_COUNT); let go in Linux's order.
[[noreturn, gnu::sysv_abi]] static void threadStart(void *from, void *argument) {
    struct Thread *thread = argument;
    struct RunQueue *queue = thread->queue;
    struct SwitchLeftovers leftovers = finishSwitch(queue, from);
    spinUnlock(&queue->lock);
    cpuInterruptsOn();
    letGo(leftovers);
    preemptEnable();
    thread->function(thread->argument);
    // Not queue: the thread may have moved since it started.
    threadExit();
}
