// Numbers given out and looked up, Linux's IDR (lib/idr.c, docs/research/PROCESSES.md): a 64-way radix tree from an ID
// to a pointer, each node marking its full branches, so the next free ID and a lookup take a step a level (3 for 64^3
// IDs). Pure: the caller's lock guards every call, and its nodes come and go in lists, so it allocates and frees them
// outside that lock. Links are published whole, so lookups can go without the lock once RCU delays the frees.
#pragma once

#include <stdint.h>

static constexpr unsigned ID_NODE_BITS = 6;
static constexpr unsigned ID_NODE_SLOTS = 1u << ID_NODE_BITS;
// The levels a 32-bit ID needs; the most nodes one can: a one-level tree grown by 5 roots, then 5 down to the ID.
static constexpr unsigned ID_TREE_LEVELS = 6;
static constexpr unsigned ID_TREE_MOST_NODES = 2 * (ID_TREE_LEVELS - 1);

// 536 bytes; zeroed before it is given to the tree.
struct IdNode {
    // A bit a slot: a taken ID in the lowest level, a branch with no free ID above it.
    uint64_t full;
    // The ID bits below this level's: 0 in the lowest. Kept here, so one load of the root tells its height too.
    uint32_t shift;
    // IDs taken in the lowest level, branches above it: at 0 the node is given back.
    uint32_t used;
    // In a list of nodes outside a tree; apart from the slots, which a lookup without the lock may still be reading.
    struct IdNode *next;
    // The IDs' values, or the nodes below.
    void *slots[ID_NODE_SLOTS];
};

// All zero when empty. It grows as higher IDs are taken and gives back every empty node, but stays as tall as its
// highest ID made it until it is empty: at most a node a level.
struct IdTree {
    struct IdNode *root;
};

// Nodes outside a tree: spares to take from, or those a release gave back.
struct IdNodes {
    struct IdNode *first;
    unsigned count;
};

void idNodesPush(struct IdNodes *nodes, struct IdNode *node);
// One node, zeroed if it went in so; nullptr from an empty list.
struct IdNode *idNodesPop(struct IdNodes *nodes);

// The lowest free ID from first to last (both allowed) taken for value, nullptr until idTreeSet for one not ready to
// be found. 0; -ENOSPC when none is free; -ENOMEM when spares holds too few nodes, with nothing changed: add one and
// call again, at most ID_TREE_MOST_NODES times.
int idTreeTake(struct IdTree *tree, struct IdNodes *spares, void *value, uint32_t first, uint32_t last, uint32_t *id);

// A taken ID's value changed, Linux's idr_replace; false for one not taken.
bool idTreeSet(struct IdTree *tree, uint32_t id, void *value);

// An ID's value; nullptr for one not taken or with none yet.
void *idTreeFind(const struct IdTree *tree, uint32_t id);

// An ID free again, the nodes it leaves empty added to freed; false for one not taken.
bool idTreeRelease(struct IdTree *tree, struct IdNodes *freed, uint32_t id);
