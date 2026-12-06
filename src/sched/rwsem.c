// The sleeping reader-writer lock (sched/rwsem.h): each function names the Linux one it follows, from
// kernel/locking/rwsem.c v6.12, without the writers' optimistic spinning (ROADMAP.md). Wakes are made under the wait
// lock, as wait queues make theirs (sched/wait.c), where Linux gathers them for after it.
#include "sched/rwsem.h"

#include "sched/thread.h"

// Linux's rwsem_waiter, on the waiter's own stack: a reader's thread is cleared (with release) once the lock is
// granted to it, the sign it may go on.
struct RwsemWaiter {
    struct ListNode node;
    struct Thread *thread;
    bool write;
    // This first waiter set the handoff bit: only it may take the lock until it is cleared.
    bool handoffSet;
    uint64_t timeout;
};

// Linux's rwsem_wake_type: what a wake may let in.
enum RwsemWake {
    // Whoever is first, a writer included.
    RWSEM_WAKE_ANY,
    // Readers only: the lock is held by readers.
    RWSEM_WAKE_READERS,
    // Readers only, the waker holding it for reading itself (a downgrade, a reader that stole it).
    RWSEM_WAKE_READ_OWNED,
};

static uint64_t now(void) {
    const struct RunQueue *queue = runQueueThisCore();
    return queue->hooks.now(queue->hooks.context);
}

static uint64_t countRead(const struct RwSemaphore *lock) {
    return __atomic_load_n(&lock->count, __ATOMIC_RELAXED);
}

static struct RwsemWaiter *firstWaiter(const struct RwSemaphore *lock) {
    return LIST_ENTRY(lock->waiters.next, struct RwsemWaiter, node);
}

// Linux's two passes: every reader let in is counted before any is woken, as a woken one could let go before it was
// counted. A woken reader may return and its thread exit at once, so the thread is held across its wake.
static void wakeGranted(struct ListNode *granted) {
    struct ListNode *node = granted->next;
    while (node != granted) {
        struct ListNode *next = node->next;
        struct RwsemWaiter *waiter = LIST_ENTRY(node, struct RwsemWaiter, node);
        struct Thread *thread = waiter->thread;
        threadGet(thread);
        __atomic_store_n(&waiter->thread, nullptr, __ATOMIC_RELEASE);
        threadWakeUp(thread, THREAD_NORMAL);
        threadPut(thread);
        node = next;
    }
}

// Linux's rwsem_mark_wake, the wait lock held and a waiter queued: a writer first is woken to try for itself (only
// for RWSEM_WAKE_ANY); a reader first lets in every queued reader, up to RWSEM_READERS_WAKE_MOST, past the writers.
// Unless the waker reads, the first reader's grant is made first, undone if a writer took the lock meanwhile; then a
// first reader kept out past its timeout sets the handoff.
static void markWake(struct RwSemaphore *lock, enum RwsemWake type) {
    struct RwsemWaiter *first = firstWaiter(lock);
    if (first->write) {
        if (type == RWSEM_WAKE_ANY) {
            threadWakeUp(first->thread, THREAD_NORMAL);
        }
        return;
    }
    // The readers overflowed: no more let in.
    if ((int64_t)countRead(lock) < 0) {
        return;
    }
    uint64_t adjustment = 0;
    if (type != RWSEM_WAKE_READ_OWNED) {
        adjustment = RWSEM_READER_BIAS;
        uint64_t old = __atomic_fetch_add(&lock->count, adjustment, __ATOMIC_RELAXED);
        if ((old & RWSEM_WRITER_LOCKED) != 0) {
            if (now() > first->timeout) {
                if ((old & RWSEM_FLAG_HANDOFF) == 0) {
                    adjustment -= RWSEM_FLAG_HANDOFF;
                }
                first->handoffSet = true;
            }
            __atomic_fetch_sub(&lock->count, adjustment, __ATOMIC_RELAXED);
            return;
        }
    }
    struct ListNode granted;
    listInit(&granted);
    unsigned woken = 0;
    struct ListNode *node = lock->waiters.next;
    while (node != &lock->waiters && woken < RWSEM_READERS_WAKE_MOST) {
        struct ListNode *next = node->next;
        if (!LIST_ENTRY(node, struct RwsemWaiter, node)->write) {
            listRemove(node);
            listAddTail(&granted, node);
            woken++;
        }
        node = next;
    }
    adjustment = woken * RWSEM_READER_BIAS - adjustment;
    uint64_t old = countRead(lock);
    // A reader let in no longer needs the handoff; nobody left waiting needs the waiters' bit.
    if (listEmpty(&lock->waiters)) {
        adjustment -= RWSEM_FLAG_WAITERS;
    }
    if ((old & RWSEM_FLAG_HANDOFF) != 0) {
        adjustment -= RWSEM_FLAG_HANDOFF;
    }
    if (adjustment != 0) {
        __atomic_fetch_add(&lock->count, adjustment, __ATOMIC_RELAXED);
    }
    wakeGranted(&granted);
}

// Linux's rwsem_cond_wake_waiter: after a waiter queued, the waiters let in that the count now allows.
static void wakeAllowed(struct RwSemaphore *lock, uint64_t count) {
    if ((count & RWSEM_WRITER_LOCKED) != 0) {
        return;
    }
    markWake(lock, (count & RWSEM_READER_MASK) != 0 ? RWSEM_WAKE_READERS : RWSEM_WAKE_ANY);
}

// Linux's rwsem_wake and rwsem_downgrade_wake.
static void wake(struct RwSemaphore *lock, enum RwsemWake type) {
    uint64_t flags = spinLockIrqSave(&lock->waitLock);
    if (!listEmpty(&lock->waiters)) {
        markWake(lock, type);
    }
    spinUnlockIrqRestore(&lock->waitLock, flags);
}

static void setRunning(struct Thread *thread) {
    __atomic_store_n(&thread->state, THREAD_RUNNING, __ATOMIC_RELAXED);
}

// Linux's rwsem_down_read_slowpath, the reader's bias already in count. The lock free of writers and handoff, the
// reader keeps it (Linux's reader stealing) and lets in the queued readers if it is the only one; but not where other
// readers hold it, so a stream of them cannot starve a writer woken and not yet run. Linux tells that by its owner's
// reader hint, set while readers hold it; with more than one reader counted and no writer, readers hold it.
static void readSlow(struct RwSemaphore *lock, uint64_t count) {
    uint64_t readers = count >> RWSEM_READER_SHIFT;
    bool readersHold = readers > 1 && (count & RWSEM_WRITER_LOCKED) == 0;
    if (!readersHold && (count & (RWSEM_WRITER_LOCKED | RWSEM_FLAG_HANDOFF)) == 0) {
        if (readers == 1 && (count & RWSEM_FLAG_WAITERS) != 0) {
            wake(lock, RWSEM_WAKE_READ_OWNED);
        }
        return;
    }
    struct Thread *thread = currentThread();
    struct RwsemWaiter waiter = {.thread = thread, .timeout = now() + RWSEM_WAIT_TIMEOUT_NS};
    uint64_t adjustment = -RWSEM_READER_BIAS;
    uint64_t flags = spinLockIrqSave(&lock->waitLock);
    if (listEmpty(&lock->waiters)) {
        // Nobody waits and no writer holds it: the bias already counted holds it.
        if ((countRead(lock) & RWSEM_WRITER_LOCKED) == 0) {
            __atomic_thread_fence(__ATOMIC_ACQUIRE);
            spinUnlockIrqRestore(&lock->waitLock, flags);
            return;
        }
        adjustment += RWSEM_FLAG_WAITERS;
    }
    listAddTail(&lock->waiters, &waiter.node);
    count = __atomic_add_fetch(&lock->count, adjustment, __ATOMIC_RELAXED);
    wakeAllowed(lock, count);
    spinUnlockIrqRestore(&lock->waitLock, flags);
    for (;;) {
        threadSetState(thread, THREAD_UNINTERRUPTIBLE);
        if (__atomic_load_n(&waiter.thread, __ATOMIC_ACQUIRE) == nullptr) {
            break;
        }
        threadSchedule();
    }
    setRunning(thread);
}

// Linux's rwsem_try_write_lock, the wait lock held: the lock taken and the waiter off the queue, or false. While the
// handoff is set only the first waiter that set it may take it; a waiter kept out past its timeout sets it.
static bool tryWriteQueued(struct RwSemaphore *lock, struct RwsemWaiter *waiter) {
    struct RwsemWaiter *first = firstWaiter(lock);
    uint64_t count = countRead(lock);
    uint64_t next = 0;
    do {
        bool handoff = (count & RWSEM_FLAG_HANDOFF) != 0;
        if (handoff && first->handoffSet && waiter != first) {
            return false;
        }
        next = count;
        if ((count & RWSEM_LOCK_MASK) != 0) {
            if (handoff || now() <= waiter->timeout) {
                return false;
            }
            next |= RWSEM_FLAG_HANDOFF;
        } else {
            next |= RWSEM_WRITER_LOCKED;
            next &= ~RWSEM_FLAG_HANDOFF;
            if (lock->waiters.next->next == &lock->waiters) {
                next &= ~RWSEM_FLAG_WAITERS;
            }
        }
    } while (!__atomic_compare_exchange_n(&lock->count, &count, next, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED));
    if ((next & RWSEM_FLAG_HANDOFF) != 0) {
        first->handoffSet = true;
        return false;
    }
    listRemove(&waiter->node);
    lock->owner = waiter->thread;
    return true;
}

// Linux's rwsem_down_write_slowpath: queued, readers before it let in if the count allows, then a try at each wake.
static void writeSlow(struct RwSemaphore *lock) {
    struct Thread *thread = currentThread();
    struct RwsemWaiter waiter = {.thread = thread, .write = true, .timeout = now() + RWSEM_WAIT_TIMEOUT_NS};
    uint64_t flags = spinLockIrqSave(&lock->waitLock);
    listAddTail(&lock->waiters, &waiter.node);
    if (firstWaiter(lock) != &waiter) {
        wakeAllowed(lock, countRead(lock));
    } else {
        __atomic_fetch_or(&lock->count, RWSEM_FLAG_WAITERS, __ATOMIC_RELAXED);
    }
    threadSetState(thread, THREAD_UNINTERRUPTIBLE);
    while (!tryWriteQueued(lock, &waiter)) {
        spinUnlockIrqRestore(&lock->waitLock, flags);
        threadSchedule();
        threadSetState(thread, THREAD_UNINTERRUPTIBLE);
        flags = spinLockIrqSave(&lock->waitLock);
    }
    setRunning(thread);
    spinUnlockIrqRestore(&lock->waitLock, flags);
}

bool rwsemReadTryLock(struct RwSemaphore *lock) {
    uint64_t count = countRead(lock);
    while ((count & RWSEM_READ_FAILED_MASK) == 0) {
        if (__atomic_compare_exchange_n(&lock->count, &count, count + RWSEM_READER_BIAS, false, __ATOMIC_ACQUIRE,
                                        __ATOMIC_RELAXED)) {
            return true;
        }
    }
    return false;
}

bool rwsemWriteTryLock(struct RwSemaphore *lock) {
    uint64_t count = 0;
    if (!__atomic_compare_exchange_n(&lock->count, &count, RWSEM_WRITER_LOCKED, false, __ATOMIC_ACQUIRE,
                                     __ATOMIC_RELAXED)) {
        return false;
    }
    lock->owner = currentThread();
    return true;
}

// Linux's rwsem_read_trylock as down_read's fast path: the bias added at once, kept if nothing in the way.
void rwsemReadLock(struct RwSemaphore *lock) {
    uint64_t count = __atomic_add_fetch(&lock->count, RWSEM_READER_BIAS, __ATOMIC_ACQUIRE);
    if ((count & RWSEM_READ_FAILED_MASK) != 0) {
        readSlow(lock, count);
    }
}

void rwsemWriteLock(struct RwSemaphore *lock) {
    if (!rwsemWriteTryLock(lock)) {
        writeSlow(lock);
    }
}

// The last reader out with waiters queued wakes them.
void rwsemReadUnlock(struct RwSemaphore *lock) {
    uint64_t count = __atomic_sub_fetch(&lock->count, RWSEM_READER_BIAS, __ATOMIC_RELEASE);
    if ((count & (RWSEM_LOCK_MASK | RWSEM_FLAG_WAITERS)) == RWSEM_FLAG_WAITERS) {
        wake(lock, RWSEM_WAKE_ANY);
    }
}

void rwsemWriteUnlock(struct RwSemaphore *lock) {
    lock->owner = nullptr;
    uint64_t old = __atomic_fetch_sub(&lock->count, RWSEM_WRITER_LOCKED, __ATOMIC_RELEASE);
    if ((old & RWSEM_FLAG_WAITERS) != 0) {
        wake(lock, RWSEM_WAKE_ANY);
    }
}

// Release, as Linux's: what the writer did stays before the readers let in.
void rwsemDowngrade(struct RwSemaphore *lock) {
    lock->owner = nullptr;
    uint64_t old = __atomic_fetch_add(&lock->count, RWSEM_READER_BIAS - RWSEM_WRITER_LOCKED, __ATOMIC_RELEASE);
    if ((old & RWSEM_FLAG_WAITERS) != 0) {
        wake(lock, RWSEM_WAKE_READ_OWNED);
    }
}
