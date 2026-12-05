// A list many cores push onto at once and one core takes whole, as Linux's llist (include/linux/llist.h): a push is
// one compare-and-swap, a take one exchange, no lock. With only these two operations no node can come back to the
// head between a load and the swap (the ABA problem), so the swap alone is safe. The scheduler's wake list
// (sched/thread.h) is one: other cores push threads woken for a core, which queues them itself.
#pragma once

struct LockFreeNode {
    struct LockFreeNode *next;
};

struct LockFreeList {
    struct LockFreeNode *first;
};

// Pushes node; true when the list was empty (Linux's llist_add), so only the first pusher sends the interrupt that
// makes the owner take them all. Release: what the pusher wrote before is seen by the taker.
static inline bool lockFreePush(struct LockFreeList *list, struct LockFreeNode *node) {
    struct LockFreeNode *first = __atomic_load_n(&list->first, __ATOMIC_RELAXED);
    do {
        node->next = first;
    } while (!__atomic_compare_exchange_n(&list->first, &first, node, true, __ATOMIC_RELEASE, __ATOMIC_RELAXED));
    return first == nullptr;
}

// Takes every node, oldest first: Linux's llist_del_all, then llist_reverse_order as its call queue does. Read each
// node's next before handing the node on: once handed on it may be pushed again.
static inline struct LockFreeNode *lockFreeTakeAll(struct LockFreeList *list) {
    struct LockFreeNode *node = __atomic_exchange_n(&list->first, nullptr, __ATOMIC_ACQUIRE);
    struct LockFreeNode *reversed = nullptr;
    while (node != nullptr) {
        struct LockFreeNode *next = node->next;
        node->next = reversed;
        reversed = node;
        node = next;
    }
    return reversed;
}

static inline bool lockFreeEmpty(const struct LockFreeList *list) {
    return __atomic_load_n(&list->first, __ATOMIC_RELAXED) == nullptr;
}
