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

// The oldest node, nullptr for an empty list.
static inline struct ListNode *listFirst(const struct ListNode *list) {
    return listEmpty(list) ? nullptr : list->next;
}
