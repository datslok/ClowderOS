// Wait queues, as Linux's (include/linux/wait.h, kernel/sched/wait.c): threads sleeping until something happens, the
// queue a lock and a list of waiters. A waiter adds itself, sets its sleep state, tests its condition, and sleeps
// unless it holds; whoever makes it hold wakes the queue. Exclusive waiters go at the tail and a wake ends after the
// given number of them, so a wake for one taker (a lock, a pipe's room) does not wake a herd; the others, at the head,
// all wake. Futexes, pipes and sockets build on these. Cost: O(1) a wait; a wake O(waiters woken + those before).
#pragma once

#include "arch/spinlock.h"
#include "lib/list.h"
#include "sched/thread.h"

// Linux's WQ_FLAG_EXCLUSIVE.
static constexpr uint32_t WAIT_EXCLUSIVE = 0x01;

struct WaitQueue {
    struct SpinLock lock;
    struct ListNode waiters;
};

struct WaitEntry;

// What a wake does to one waiter, Linux's wait_queue_func_t: true when it woke it.
typedef bool WaitWakeFunction(struct WaitEntry *entry, unsigned states);

struct WaitEntry {
    struct ListNode node;
    struct Thread *thread;
    WaitWakeFunction *wake;
    uint32_t flags;
};

void waitQueueInit(struct WaitQueue *queue);

// The running thread's entry, as Linux's DEFINE_WAIT: woken by threadWakeUp, taken off the queue once woken
// (autoremove_wake_function), so a waiter looping again is added again.
void waitEntryInit(struct WaitEntry *entry);

// Linux's prepare_to_wait and prepare_to_wait_exclusive: entry on the queue unless there already, at the head or the
// tail; the running thread's state set to state, with its barrier, under the queue's lock.
void waitPrepare(struct WaitQueue *queue, struct WaitEntry *entry, unsigned state);
void waitPrepareExclusive(struct WaitQueue *queue, struct WaitEntry *entry, unsigned state);

// Linux's finish_wait: the running thread running again, entry off the queue if no wake took it off.
void waitFinish(struct WaitQueue *queue, struct WaitEntry *entry);

// Linux's __wake_up: each waiter in a state of states woken in turn, stopping after exclusive exclusive ones are woken
// (0: all); returns how many exclusive ones woke.
unsigned waitWake(struct WaitQueue *queue, unsigned states, unsigned exclusive);

// Linux's wake_up and wake_up_all.
static inline void wakeUp(struct WaitQueue *queue) {
    waitWake(queue, THREAD_NORMAL, 1);
}

static inline void wakeUpAll(struct WaitQueue *queue) {
    waitWake(queue, THREAD_NORMAL, 0);
}

// Linux's waitqueue_active: whether anyone waits, read without the lock. Racy alone: a waker skipping the wake when
// none waits needs waitQueueHasSleeper.
static inline bool waitQueueActive(const struct WaitQueue *queue) {
    return listLinkedCareful(&queue->waiters);
}

// Linux's wq_has_sleeper: the full barrier orders the waker's condition before the look, pairing with the waiter's
// barrier after its state, so a waiter added just now is seen or sees the condition.
static inline bool waitQueueHasSleeper(const struct WaitQueue *queue) {
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    return waitQueueActive(queue);
}

// Linux's ___wait_event: sleeps uninterruptibly on queue, entered by prepare, until condition holds, tested after each
// wake.
#define waitEventBy(queue, condition, prepare)                                                                         \
    do {                                                                                                               \
        if (condition) {                                                                                               \
            break;                                                                                                     \
        }                                                                                                              \
        struct WaitEntry waitEntry_;                                                                                   \
        waitEntryInit(&waitEntry_);                                                                                    \
        for (;;) {                                                                                                     \
            prepare((queue), &waitEntry_, THREAD_UNINTERRUPTIBLE);                                                     \
            if (condition) {                                                                                           \
                break;                                                                                                 \
            }                                                                                                          \
            threadSchedule();                                                                                          \
        }                                                                                                              \
        waitFinish((queue), &waitEntry_);                                                                              \
    } while (0)

// Linux's wait_event, and its exclusive form, wait_event_exclusive_cmd's: one woken by a wake for one, as a pipe's
// readers and writers wait (a waker that leaves more to take wakes the next itself). The interruptible forms come with
// signals.
#define waitEvent(queue, condition) waitEventBy(queue, condition, waitPrepare)
#define waitEventExclusive(queue, condition) waitEventBy(queue, condition, waitPrepareExclusive)
