// Kernel threads on each core and the scheduler choosing among them (docs/research/SCHEDULER.md): a thread is its own
// kernel stack plus this struct; a core's run queue holds its runnable threads in EEVDF's queue (sched/fair.h) and
// runs the one it picks, or the core's idle thread when none is queued. A thread runs until it yields, sleeps, exits,
// or is preempted: the slice's timer, armed only while another thread waits, or a woken thread owed the core asks for
// a switch, taken where nothing holds preemption off (arch/preempt.h). Pure: memory, the clock, the timer and the
// interrupt to another core come through the caller's hooks, so the Windows tests run real threads on heap stacks
// with a fake clock, Windows threads standing in for cores.
//
// Sleeping and waking are Linux's (kernel/sched/core.c's try_to_wake_up): a thread sets its sleep state, tests its
// condition, then calls threadSchedule; a waker sets the condition, then wakes it. Each side's full barrier between
// the two orders them, so a wake is never lost between the test and the sleep.
#pragma once

#include "arch/fpu.h"
#include "arch/idt.h"
#include "arch/segments.h"
#include "arch/spinlock.h"
#include "lib/lock_free_list.h"
#include "lib/refcount.h"
#include "mm/address_space.h"
#include "mm/layout.h"
#include "sched/cpu_time.h"
#include "sched/fair.h"
#include "speculation/wishes.h"

#include <stddef.h>
#include <stdint.h>

// A thread's stack is KERNEL_STACK_SIZE (mm/layout.h), as every core's and the boot's: an adopted one is the same.
// Linux's STACK_END_MAGIC, written at a stack's lowest word and checked at each switch away: a write that skipped the
// guard page is caught there.
static constexpr uint64_t STACK_END_MAGIC = 0x57AC6E9D;
// Linux's TASK_COMM_LEN: 15 characters and the null.
static constexpr size_t THREAD_NAME_SIZE = 16;
// Linux's NR_CACHED_STACKS: freed stacks a core keeps, as vmalloc is slow and enough vfrees force a TLB flush.
static constexpr size_t STACK_CACHE_SIZE = 2;
// The slice's timer, as Linux's hrtick_start: never sooner than 10 us ("that just doesn't make sense and can cause
// timer DoS"), and not moved for a change of 5 us or less (hrtick_needs_rearm).
static constexpr uint64_t SLICE_TIMER_MIN_NS = 10'000;
static constexpr uint64_t SLICE_TIMER_SLACK_NS = 5'000;

// A thread's state, Linux's __state with Linux's values (include/linux/sched.h): what the thread wants, not where it
// is. Running means runnable; whether it is queued is its fair entity's onQueue, whether a core is on its stack its
// onCore.
static constexpr unsigned THREAD_RUNNING = 0x0000;
static constexpr unsigned THREAD_INTERRUPTIBLE = 0x0001;
static constexpr unsigned THREAD_UNINTERRUPTIBLE = 0x0002;
static constexpr unsigned THREAD_DEAD = 0x0080;
// Being woken: off every queue, on its way to one.
static constexpr unsigned THREAD_WAKING = 0x0200;
// Made, never queued: placed as new when first added.
static constexpr unsigned THREAD_NEW = 0x0800;
// Linux's TASK_NORMAL: the states a plain wake ends.
static constexpr unsigned THREAD_NORMAL = THREAD_INTERRUPTIBLE | THREAD_UNINTERRUPTIBLE;

// What another core asks of a run queue by its interrupt (runQueueKicked): a switch, Linux's remote resched_curr; the
// slice's timer looked at, as two now share the core (Linux's hrtick_start on another core); a balance for the idle
// cores, if this one is idle (Linux's NOHZ_BALANCE_KICK, sched/nohz.h).
static constexpr uint32_t RUN_QUEUE_KICK_RESCHED = 1u << 0;
static constexpr uint32_t RUN_QUEUE_KICK_SLICE = 1u << 1;
static constexpr uint32_t RUN_QUEUE_KICK_BALANCE = 1u << 2;

typedef void ThreadFunction(void *argument);

struct RunQueue;
struct SchedCores;
struct Process;

// What a thread registered with rseq(2), Linux's struct rseq_data (syscall/rseq.h).
struct RseqState {
    // The area's user address, 0 for none; its size and the signature before each abort address.
    uint64_t area;
    uint32_t size;
    uint32_t signature;
    // The core last written there.
    uint32_t core;
    // Switched out since it was last in user mode: set by the switch, looked at on the way back, where user memory may
    // be touched. Its own core's alone, with interrupts off.
    bool switchedOut;
};

struct Thread {
    // Where the switch left the stack, while the thread is not running.
    uintptr_t stackPointer;
    // The stack's lowest byte, KERNEL_STACK_SIZE bytes below its top.
    void *stack;
    // THREAD_RUNNING and the rest: read by wakers on other cores, so atomic.
    unsigned state;
    // A core is still on its stack, Linux's on_cpu: set before the switch into it, cleared with release by the next
    // thread once the switch away is done. A waker waits for it before queueing the thread again.
    bool onCore;
    // Its place in EEVDF's queue; the idle thread has none in use.
    struct FairEntity fair;
    // Its time in user mode, and the last answer of threadCpuTime, under its queue's lock (Linux's prev_cputime).
    struct UserCycles userCycles;
    struct CpuTime toldTime;
    // For getrusage(2), written only where the thread runs: page faults handled without waiting for a disk (Linux's
    // min_flt); switches away as it slept or ended (nvcsw), and while it could still run, a yield's too (nivcsw).
    uint64_t minorFaults;
    uint64_t voluntarySwitches;
    uint64_t involuntarySwitches;
    // Its core's queue, Linux's task_cpu.
    struct RunQueue *queue;
    // Holders of this struct, Linux's usage (threadGet): the thread itself until its exit's switch, and each other.
    struct Refcount references;
    // Wakes of this thread one at a time, Linux's pi_lock.
    struct SpinLock wakeLock;
    // On a core's wake list while woken from another core.
    struct LockFreeNode wakeNode;
    // Bound to its core, Linux's kthread_bind: made for one core, or a core's idle thread; a wake never moves it.
    bool pinned;
    // The core it ran on before its last, Linux's recent_used_cpu: a wake tries it.
    unsigned recentCore;
    // Linux's record_wakee, kept by this thread as a waker: the thread it last woke, how often it woke another than
    // the last (halved once a second, from wakeeFlipDecay), read by a wake's wake_wide.
    struct Thread *lastWakee;
    unsigned wakeeFlips;
    uint64_t wakeeFlipDecay;
    ThreadFunction *function;
    void *argument;
    // The address space it runs in, holding a reference until it exits (Linux's mm); nullptr for a kernel thread,
    // which runs in whatever its core has loaded (active_mm).
    struct AddressSpace *space;
    // Its ID, Linux's pid, what gettid answers: from its making to its exit its own alone (sched/thread_id.h); 0 for a
    // core's idle thread, as Linux's.
    uint32_t id;
    // The process it belongs to, holding a reference until this struct is freed (proc/process.h); nullptr for a kernel
    // thread. The scheduler never looks into it.
    struct Process *process;
    // The user address set_tid_address(2) gave, Linux's clear_child_tid; 0 for none.
    uint64_t clearChildTid;
    // Its vector registers' area and state; no area for a kernel thread, which has none.
    struct FpuState fpu;
    // A user thread's segment registers while it is off its core.
    struct UserSegments segments;
    // The user address of its list of robust futexes, Linux's robust_list: set by set_robust_list(2), 0 for none.
    uint64_t robustList;
    struct RseqState rseq;
    // What it asked of the defences between programs; its core's registers follow while it runs. A kernel thread's:
    // none.
    struct SpeculationWishes wishes;
    // How it ended, Linux's exit_code: exit's status in bits 8-15, as wait4 reports it; a signal's number when one
    // killed it.
    int exitCode;
    // A signal that kills it on its way back to user mode, from a fault in its code; 0 for none. Its own core's alone.
    int fatalSignal;
    char name[THREAD_NAME_SIZE];
};

// Where threads, stacks and time come from, and what the queue reports.
struct RunQueueHooks {
    // KERNEL_STACK_SIZE bytes, zeroed; nullptr when memory runs out.
    void *(*allocateStack)(void *context);
    void (*freeStack)(void *context, void *stack);
    // A zeroed thread; nullptr when memory runs out.
    struct Thread *(*allocateThread)(void *context);
    void (*freeThread)(void *context, struct Thread *thread);
    // The running thread begins its exit, still whole and able to sleep: the kernel takes its ID back.
    void (*exiting)(void *context, struct Thread *thread);
    // A thread's stack end found overwritten as it switched away: the kernel panics.
    void (*stackCorrupted)(void *context, struct Thread *thread);
    // A thread's reference count misused, now saturated (lib/refcount.h), problem in Linux's words: the kernel warns.
    void (*referenceBroken)(void *context, struct Thread *thread, const char *problem);
    // The scheduler entered while something else holds preemption off (count, without the reschedule bit, is not
    // PREEMPT_OFFSET): the kernel panics, Linux's "scheduling while atomic".
    void (*schedulingWhileAtomic)(void *context, struct Thread *thread, uint64_t count);
    // The thread now running, once on its stack, so the kernel watches that stack's guard page.
    void (*running)(void *context, struct Thread *thread);
    // Loads space's tables on this core (CR3), before the switch onto a thread running in it, its TLB entries flushed
    // unless they follow its changes up to generation; also for a space the core kept loaded that changed.
    void (*loadSpace)(void *context, struct AddressSpace *space, uint64_t generation);
    // Loads the kernel's own tables (root) on this core, as Linux's switch to init_mm: a space left at its last user's
    // exit (runQueueLeaveSpace).
    void (*loadKernelTables)(void *context, uint64_t root);
    // Saves the leaving thread's vector registers into its area (arch/fpu.h), before the switch.
    void (*saveFpu)(void *context, struct Thread *thread);
    // Saves the leaving user thread's segment registers, and loads the next one's (arch/segments.h), before the
    // switch.
    void (*saveSegments)(void *context, struct Thread *thread);
    void (*loadSegments)(void *context, struct Thread *thread);
    // Drops the core's branch guesses, and sets its registers to the next thread's wishes, where they differ from the
    // leaving one's.
    void (*dropGuesses)(void *context);
    void (*applyWishes)(void *context, const struct SpeculationWishes *wishes);
    // The clock, in nanoseconds.
    uint64_t (*now)(void *context);
    // The TSC, and how long cycles of it last in nanoseconds, for threads' time in user mode.
    uint64_t (*tsc)(void *context);
    uint64_t (*tscSpan)(void *context, uint64_t cycles);
    // The slice's timer on this core: armed for the clock's deadlineNs, replacing what it held, or disarmed. Its
    // expiry calls runQueueSliceExpired from its interrupt.
    void (*armSlice)(void *context, uint64_t deadlineNs);
    void (*disarmSlice)(void *context);
    // Called from another core: the interrupt to this queue's core, whose handler calls runQueueKicked.
    void (*kick)(void *context, struct RunQueue *queue);
    void *context;
};

// What the queue's wakes took, as Linux's schedstats (ttwu_count, ttwu_local): counted where the wake is queued.
struct RunQueueWakes {
    // Woken from this core; from another sharing its cache, queued under this lock; from the wake list.
    uint64_t local;
    uint64_t remote;
    uint64_t listed;
};

// The levels a core balances over, Linux's sched domains SMT, MC and PKG (sched/balance.h).
enum SchedLevel { SCHED_LEVEL_SMT, SCHED_LEVEL_CACHE, SCHED_LEVEL_MACHINE, SCHED_LEVELS };

// A core's state for the pull before idling, Linux's rq avg_idle, idle_stamp and max_idle_balance_cost and each
// domain's max_newidle_lb_cost and last_decay_max_lb_cost (per core, as Linux's domains are): kept by sched/balance.c.
struct RunQueueIdle {
    // The average time idle once a pull found nothing; when it began, 0 when not idle so.
    uint64_t average;
    uint64_t stamp;
    // The worst time a whole pull took, and each level's, decayed from levelDecay on.
    uint64_t maxCost;
    uint64_t levelCost[SCHED_LEVELS];
    uint64_t levelDecay[SCHED_LEVELS];
};

// A core's periodic balance, done for it by the idle core kicked while it idles (sched/nohz.h): Linux's rq
// next_balance and each domain's last_balance, balance_interval (in ms, 0 until first changed: the level's least) and
// nr_balance_failed. Written by whichever core balances for it, so read and written atomically; kept by
// sched/balance.c.
struct RunQueueBalance {
    uint64_t next;
    uint64_t last[SCHED_LEVELS];
    uint32_t interval[SCHED_LEVELS];
    uint32_t failed[SCHED_LEVELS];
    // In the machine's idle map, Linux's nohz_tick_stopped: set going idle, cleared by its own kick check; this core's
    // alone, with interrupts off.
    bool idleMarked;
    // Kicked to balance for the idle cores, Linux's nohz_idle_balance: set by the kick's interrupt on an idle core,
    // taken by its idle loop.
    bool kicked;
};

struct RunQueue {
    // Linux's rq->lock: taken with interrupts off, held across a switch and released by the thread switched to.
    struct SpinLock lock;
    struct FairQueue fair;
    struct Thread *current;
    // Runs when nothing is queued; never in the fair queue.
    struct Thread *idle;
    // An exited thread, freed by the next one once nothing runs on its stack, as Linux's finish_task_switch.
    struct Thread *dead;
    struct CoreGuesses guesses;
    // The address space loaded on this core, holding a reference (Linux's cpu_tlbstate.loaded_mm); nullptr until a
    // thread with one runs. The one it replaced, let go by the next thread after the switch (Linux's rq->prev_mm).
    struct AddressSpace *loadedSpace;
    struct AddressSpace *droppedSpace;
    // The loaded space's tlbGeneration when loadSpace last had it.
    uint64_t loadedGeneration;
    // The slice's timer as last armed: only while more than one thread is queued and one of them runs.
    uint64_t sliceDeadline;
    bool sliceArmed;
    void *cachedStacks[STACK_CACHE_SIZE];
    size_t cachedCount;
    // Threads other cores woke for this one to queue itself, Linux's wake_list: the first pushed sends the kick.
    struct LockFreeList wakeList;
    // RUN_QUEUE_KICK_ bits other cores asked for, taken by runQueueKicked.
    uint32_t kicks;
    // The last-level cache this core shares (set by the caller once known, atomically; 0 until then): a waker sharing
    // it takes the queue's lock, one that does not leaves the wake to the wake list, as Linux's ttwu_queue_cond.
    unsigned cacheId;
    // Its core's number, and every core's queue and topology once all are up (sched/place.h; nullptr until then,
    // set with release): set by the caller.
    unsigned number;
    struct SchedCores *cores;
    struct RunQueueIdle newIdle;
    struct RunQueueBalance balance;
    struct RunQueueWakes wakes;
    struct RunQueueHooks hooks;
};

// Defined by the caller (the kernel's sched/kernel_sched.c, the tests' fake): the running core's queue, and the thread
// running on it, Linux's this_rq and current. The thread is read in one instruction, so a preemption cannot split it.
struct RunQueue *runQueueThisCore(void);
struct Thread *currentThread(void);

// The running thread's wishes changed, its core's registers with them; dropGuesses: and the guesses made until now
// dropped, where the core drops any. Linux's task_update_spec_tif.
void threadSetWishes(struct SpeculationWishes wishes, bool dropGuesses);

// Defined above, in proc/process.c: a freed thread's reference to its process let go, the last freeing it. No sleeping:
// called by the next thread after a switch, or by whoever held the thread last.
void processPut(struct Process *process);

// The context already running (a core's boot stack, with stack its lowest byte) as a thread: the core's idle thread.
void threadAdopt(struct Thread *thread, const char *name, void *stack);

// A core's queue, idle (adopted) running; baseSlice is EEVDF's (fairBaseSlice).
void runQueueInit(struct RunQueue *queue, struct Thread *idle, struct RunQueueHooks hooks, uint64_t baseSlice);

// A thread that will run function(argument) on queue once added, then exit, at nice 0; nullptr when memory runs out,
// with nothing kept. name is truncated to THREAD_NAME_SIZE - 1 characters. Its stack and the thread come from the
// calling core's cache and hooks, whichever queue it is for, as Linux's fork.
struct Thread *threadMake(struct RunQueue *queue, ThreadFunction *function, void *argument, const char *name);

// A thread made and not yet queued runs in space, a user of it until it exits (Linux's exit_mm).
void threadSetSpace(struct Thread *thread, struct AddressSpace *space);

// Linux's flush_tlb_func for freed tables (mm/address_space.h's leaveCores), on this core's queue with interrupts off:
// space, if loaded here, swapped for the kernel's tables and dropped; this core's mark in it cleared either way. Never
// the last drop: the caller, its last user's put, holds the users' own reference.
void runQueueLeaveSpace(struct RunQueue *queue, struct AddressSpace *space);

// Linux's flush_tlb_func after an unmap freed tables (the flush's freedTables, mm/address_space.h), on another core's
// queue with interrupts off: space loaded for the running thread is loaded again at generation, a full flush; loaded
// lazily, for a kernel thread, it is left as runQueueLeaveSpace's, as Linux's switch to init_mm, the mark cleared at
// once rather than at a later flush; not loaded, only the mark goes. Never the last drop: the unmapping thread is a
// user.
void runQueueTablesFreed(struct RunQueue *queue, struct AddressSpace *space, uint64_t generation);

// Where a thread's user registers are kept while it is in the kernel: the top of its stack, where an entry from user
// mode builds its frame (Linux's task_pt_regs). Every thread's kernel stack starts below it.
static inline struct InterruptFrame *threadUserFrame(const struct Thread *thread) {
    return (struct InterruptFrame *)((uintptr_t)thread->stack + KERNEL_STACK_SIZE) - 1;
}

// A new thread queued, on this core or another, Linux's wake_up_new_task: at V with half a slice's deadline. The idle
// thread running is preempted at once, when preemption allows; another only by a shorter slice. A running thread now
// sharing the core gets the slice's timer.
void runQueueAdd(struct RunQueue *queue, struct Thread *thread);

// Linux's set_current_state: the running thread's state with a full barrier after, so the condition it then tests is
// read after a waker can see the state.
static inline void threadSetState(struct Thread *thread, unsigned state) {
    __atomic_store_n(&thread->state, state, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}

// Linux's schedule: the running thread, if its state is a sleep, leaves its queue (kept queued owing time, delayed
// dequeue) until woken; the queue picks again. Called with nothing holding preemption off.
void threadSchedule(void);

// Linux's try_to_wake_up: wakes thread if its state is one of states, queueing it on its core again; true when it
// woke it. From any core and from interrupts, never from an NMI. On another core the wake takes that core's lock if
// both share a cache and it is busy, else goes on its wake list and kicks it; a thread still switching away there is
// waited for (onCore).
bool threadWakeUp(struct Thread *thread, unsigned states);

// Linux's sched_yield: the running thread gives up the rest of its slice if owed none, and this core's queue picks
// again. Interrupts off across the switch, as they were found after.
void threadYield(void);

// How long thread has run, in nanoseconds, up to now if it is running, on any core: Linux's task_sched_runtime.
uint64_t threadRuntime(struct Thread *thread);

// The same, split into user mode and the kernel: Linux's task_cputime_adjusted.
struct CpuTime threadCpuTime(struct Thread *thread);

// The running thread ends, as a thread function returning does: its state set dead under its wake lock, as Linux's
// set_special_state, so a waker that read an older sleep state cannot overwrite it; the next thread, or the idle one,
// gives back its stack and lets go of its own reference.
[[noreturn]] void threadExit(void);

// Linux's get_task_struct and put_task_struct: a thread's struct (not its stack) kept past its exit, for whoever keeps
// a pointer to it, a waker's above all; the last put frees it. threadMake hands out no reference, as Linux's
// kthread_create: a caller keeping the pointer past the thread's start gets one before queueing it. A misused count is
// reported (referenceBroken) and the thread leaks.
void threadGet(struct Thread *thread);
void threadPut(struct Thread *thread);

// The slice's timer fired, from its interrupt (Linux's hrtick): the running thread's time counted, a switch asked
// for, made on the interrupt's return.
void runQueueSliceExpired(struct RunQueue *queue);

// The kick's interrupt on the queue's own core, Linux's scheduler_ipi: the wake list's threads queued, what was
// asked done; a switch it wants is made on the interrupt's return.
void runQueueKicked(struct RunQueue *queue);

// Linux's preempt_schedule, for arch/preempt.h's preemptSchedule, on this core's queue: switches while a reschedule
// is wanted, if nothing holds preemption off and interrupts are on; else the switch waits for the next chance.
void threadPreempt(void);

// Linux's preempt_schedule_irq, for arch/preempt.h's preemptScheduleIrq: an interrupt returning, interrupts off.
void threadPreemptIrq(void);

// The interrupt to queue's core for what (RUN_QUEUE_KICK_ bits), sent only for what it was not yet asked.
void runQueueKick(struct RunQueue *queue, uint32_t what);

// Linux's attach_task after a balance moved thread to queue for an idle core, queue's lock held: its running thread
// (the idle one) asked to give way, the machine marked overloaded at two threads, a shared core's slice timed.
void runQueueAttach(struct RunQueue *queue, struct Thread *thread);

// Whether only the idle thread is left: none queued, none running but it.
bool runQueueOnlyIdle(const struct RunQueue *queue);
