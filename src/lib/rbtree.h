// A red-black tree, intrusive as Linux's: the node lives inside the caller's struct, so the tree allocates nothing.
// No path from the root is more than twice as long as another, so the depth stays at most 2 log2(n + 1) and an insert
// or erase is O(log n), with at most 2 rotations to insert and 3 to erase. The caller walks down by its own key and
// says where the new node goes, as Linux's rb_link_node, so the tree knows nothing of keys.
//
// Augmented: a tree may keep a value in each node computed from its children's (the largest free range below, for the
// vmalloc area). Its update callback recomputes one node, and the tree calls it on every node whose subtree changed,
// bottom up (docs/research/VMALLOC.md).
#pragma once

#include <stddef.h>
#include <stdint.h>

// The parent's address and the node's colour in its lowest bit, as Linux's __rb_parent_color: nodes are aligned to 8.
struct RbNode {
    uintptr_t parentAndColour;
    struct RbNode *left;
    struct RbNode *right;
};

struct RbTree {
    struct RbNode *root;
};

// Recomputes node's own value from its children's (left and right, nullptr for none).
typedef void RbUpdate(struct RbNode *node);

// The struct holding a node: its address less the member's offset, as Linux's container_of.
#define RB_ENTRY(node, type, member) ((type *)((char *)(node) - offsetof(type, member)))

// Links node where the caller's walk ended: link is &parent->left, &parent->right, or &tree->root with parent
// nullptr; then recolours and rotates. update may be nullptr for a tree with no value.
void rbInsert(struct RbTree *tree, struct RbNode *node, struct RbNode *parent, struct RbNode **link, RbUpdate *update);

// Takes node out of the tree, which must hold it.
void rbErase(struct RbTree *tree, struct RbNode *node, RbUpdate *update);

// After node's own value changed in place (its range grew or shrank): it and every node above it recomputed, so a
// value computed from children holds again. O(log n); nothing for update nullptr.
void rbPropagate(struct RbNode *node, RbUpdate *update);

struct RbNode *rbParent(const struct RbNode *node);
// In key order; nullptr past either end or for an empty tree.
struct RbNode *rbFirst(const struct RbTree *tree);
struct RbNode *rbLast(const struct RbTree *tree);
struct RbNode *rbNext(const struct RbNode *node);
struct RbNode *rbPrevious(const struct RbNode *node);

// Whether node is red: for tests that check the colour rules.
bool rbIsRed(const struct RbNode *node);
