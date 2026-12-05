// Wait queues (sched/wait.h); each function names the Linux one it follows, from kernel/sched/wait.c.
#include "sched/wait.h"

void waitQueueInit(struct WaitQueue *queue) {
    *queue = (struct WaitQueue){};
    listInit(&queue->waiters);
}

// Linux's autoremove_wake_function: off the queue once woken, careful, as finish_wait looks without the lock.
static bool wakeAndRemove(struct WaitEntry *entry, unsigned states) {
    bool woken = threadWakeUp(entry->thread, states);
    if (woken) {
        listRemoveCareful(&entry->node);
    }
    return woken;
}

void waitEntryInit(struct WaitEntry *entry) {
    *entry = (struct WaitEntry){.thread = currentThread(), .wake = wakeAndRemove};
    listInit(&entry->node);
}

static void prepare(struct WaitQueue *queue, struct WaitEntry *entry, unsigned state, bool exclusive) {
    uint64_t flags = spinLockIrqSave(&queue->lock);
    if (!listLinked(&entry->node)) {
        if (exclusive) {
            entry->flags |= WAIT_EXCLUSIVE;
            listAddTail(&queue->waiters, &entry->node);
        } else {
            entry->flags &= ~WAIT_EXCLUSIVE;
            listAdd(&queue->waiters, &entry->node);
        }
    }
    threadSetState(entry->thread, state);
    spinUnlockIrqRestore(&queue->lock, flags);
}

void waitPrepare(struct WaitQueue *queue, struct WaitEntry *entry, unsigned state) {
    prepare(queue, entry, state, false);
}

void waitPrepareExclusive(struct WaitQueue *queue, struct WaitEntry *entry, unsigned state) {
    prepare(queue, entry, state, true);
}

// Without the lock when a wake already took the entry off, as Linux's: the common case after a sleep.
void waitFinish(struct WaitQueue *queue, struct WaitEntry *entry) {
    __atomic_store_n(&entry->thread->state, THREAD_RUNNING, __ATOMIC_RELAXED);
    if (!listLinkedCareful(&entry->node)) {
        return;
    }
    uint64_t flags = spinLockIrqSave(&queue->lock);
    listRemove(&entry->node);
    spinUnlockIrqRestore(&queue->lock, flags);
}

// Linux's __wake_up_common: the next entry read first, as a woken one leaves the list.
unsigned waitWake(struct WaitQueue *queue, unsigned states, unsigned exclusive) {
    unsigned left = exclusive;
    uint64_t flags = spinLockIrqSave(&queue->lock);
    struct ListNode *node = queue->waiters.next;
    while (node != &queue->waiters) {
        struct ListNode *next = node->next;
        struct WaitEntry *entry = LIST_ENTRY(node, struct WaitEntry, node);
        bool isExclusive = (entry->flags & WAIT_EXCLUSIVE) != 0;
        if (entry->wake(entry, states) && isExclusive && --left == 0) {
            break;
        }
        node = next;
    }
    spinUnlockIrqRestore(&queue->lock, flags);
    return exclusive - left;
}
