// A doubly linked list, intrusive and circular as Linux's list_head: the node lives inside the caller's struct, so the
// list allocates nothing, and the head is a node of its own, so adding and removing never test for an end.
#pragma once

#include <stddef.h>

struct ListNode {
    struct ListNode *next;
    struct ListNode *prev;
};

// The struct holding a node: its address less the member's offset, as Linux's list_entry.
#define LIST_ENTRY(node, type, member) ((type *)((char *)(node) - offsetof(type, member)))

// An empty list, or a node on none: it points to itself.
static inline void listInit(struct ListNode *node) {
    node->next = node;
    node->prev = node;
}

static inline bool listEmpty(const struct ListNode *list) {
    return list->next == list;
}

// Whether node is on a list: false once listRemove took it off, or after listInit.
static inline bool listLinked(const struct ListNode *node) {
    return node->next != node;
}

static inline void listAddTail(struct ListNode *list, struct ListNode *node) {
    node->prev = list->prev;
    node->next = list;
    list->prev->next = node;
    list->prev = node;
}

// Takes node off its list and leaves it pointing to itself, as Linux's list_del_init.
static inline void listRemove(struct ListNode *node) {
    node->prev->next = node->next;
    node->next->prev = node->prev;
    listInit(node);
}

// At the head: the newest first, as Linux's list_add.
static inline void listAdd(struct ListNode *list, struct ListNode *node) {
    node->next = list->next;
    node->prev = list;
    list->next->prev = node;
    list->next = node;
}

// listRemove for a node another core may test with listLinkedCareful without the list's lock: its next written last,
// with release, as Linux's list_del_init_careful.
static inline void listRemoveCareful(struct ListNode *node) {
    node->prev->next = node->next;
    node->next->prev = node->prev;
    node->prev = node;
    __atomic_store_n(&node->next, node, __ATOMIC_RELEASE);
}

// Whether node is on a list, safe without the lock against listRemoveCareful, as Linux's !list_empty_careful: off only
// when both links point back, so a removal half seen still counts as on.
static inline bool listLinkedCareful(const struct ListNode *node) {
    const struct ListNode *next = __atomic_load_n(&node->next, __ATOMIC_ACQUIRE);
    return next != node || next != __atomic_load_n(&node->prev, __ATOMIC_RELAXED);
}

// The oldest node, nullptr for an empty list.
static inline struct ListNode *listFirst(const struct ListNode *list) {
    return listEmpty(list) ? nullptr : list->next;
}
