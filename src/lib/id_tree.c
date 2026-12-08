#include "lib/id_tree.h"

#include "lib/errno.h"

void idNodesPush(struct IdNodes *nodes, struct IdNode *node) {
    node->next = nodes->first;
    nodes->first = node;
    nodes->count++;
}

struct IdNode *idNodesPop(struct IdNodes *nodes) {
    struct IdNode *node = nodes->first;
    if (node != nullptr) {
        nodes->first = node->next;
        node->next = nullptr;
        nodes->count--;
    }
    return node;
}

static unsigned slotOf(const struct IdNode *node, uint64_t id) {
    return (unsigned)(id >> node->shift) % ID_NODE_SLOTS;
}

// Whether node, a root, reaches id.
static bool reaches(const struct IdNode *node, uint64_t id) {
    return id >> node->shift < ID_NODE_SLOTS;
}

// The shift of the lowest root reaching id.
static uint32_t shiftFor(uint32_t id) {
    uint32_t shift = 0;
    while (id >> shift >= ID_NODE_SLOTS) {
        shift += ID_NODE_BITS;
    }
    return shift;
}

// Release: a reader following the link sees the node or value whole.
static void setSlot(struct IdNode *node, unsigned slot, void *value) {
    __atomic_store_n(&node->slots[slot], value, __ATOMIC_RELEASE);
}

static void setRoot(struct IdTree *tree, struct IdNode *root) {
    __atomic_store_n(&tree->root, root, __ATOMIC_RELEASE);
}

// The lowest free ID from id on, past 32 bits when none is. A branch with a free ID, but none from id on, sends the
// walk back to the root past that branch: at most once a level, as from its start any branch not full has one.
static uint64_t nextFree(const struct IdTree *tree, uint64_t id) {
    const struct IdNode *node = tree->root;
    while (node != nullptr && reaches(tree->root, id)) {
        uint64_t open = ~node->full >> slotOf(node, id);
        if (open == 0) {
            uint64_t span = (uint64_t)ID_NODE_SLOTS << node->shift;
            id = (id / span + 1) * span;
            node = tree->root;
            continue;
        }
        unsigned skipped = (unsigned)__builtin_ctzll(open);
        if (skipped != 0) {
            id = ((id >> node->shift) + skipped) << node->shift;
        }
        if (node->shift == 0) {
            return id;
        }
        node = node->slots[slotOf(node, id)];
    }
    return id;
}

// The nodes taking id would add: a root a level grown, and one a level missing on the way down.
static unsigned nodesNeeded(const struct IdTree *tree, uint32_t id) {
    const struct IdNode *node = tree->root;
    uint32_t levelsBelow = shiftFor(id) / ID_NODE_BITS;
    if (node == nullptr) {
        return levelsBelow + 1;
    }
    if (!reaches(node, id)) {
        return levelsBelow - node->shift / ID_NODE_BITS + levelsBelow;
    }
    while (node->shift != 0) {
        const struct IdNode *below = node->slots[slotOf(node, id)];
        if (below == nullptr) {
            return node->shift / ID_NODE_BITS;
        }
        node = below;
    }
    return 0;
}

// Roots added until one reaches id, the old one each time the new one's first branch; an empty tree gets the one.
static void grow(struct IdTree *tree, struct IdNodes *spares, uint32_t id) {
    if (tree->root == nullptr) {
        struct IdNode *root = idNodesPop(spares);
        root->shift = shiftFor(id);
        setRoot(tree, root);
    }
    while (!reaches(tree->root, id)) {
        struct IdNode *old = tree->root;
        struct IdNode *root = idNodesPop(spares);
        root->shift = old->shift + ID_NODE_BITS;
        root->used = 1;
        root->full = old->full == UINT64_MAX;
        root->slots[0] = old;
        setRoot(tree, root);
    }
}

// The nodes from the root to id's lowest one, in path; how many, 0 when one is missing.
static unsigned walk(const struct IdTree *tree, uint32_t id, struct IdNode *path[ID_TREE_LEVELS]) {
    struct IdNode *node = tree->root;
    if (node == nullptr || !reaches(node, id)) {
        return 0;
    }
    unsigned depth = 0;
    while (node != nullptr) {
        path[depth++] = node;
        if (node->shift == 0) {
            return depth;
        }
        node = node->slots[slotOf(node, id)];
    }
    return 0;
}

// The lowest node holding a taken id, with the path to it; nullptr for one not taken.
static struct IdNode *takenNode(const struct IdTree *tree, uint32_t id, struct IdNode *path[ID_TREE_LEVELS],
                                unsigned *depth) {
    *depth = walk(tree, id, path);
    if (*depth == 0) {
        return nullptr;
    }
    struct IdNode *node = path[*depth - 1];
    return (node->full >> slotOf(node, id) & 1) != 0 ? node : nullptr;
}

int idTreeTake(struct IdTree *tree, struct IdNodes *spares, void *value, uint32_t first, uint32_t last, uint32_t *id) {
    uint64_t found = nextFree(tree, first);
    if (found > last) {
        return -ENOSPC;
    }
    uint32_t taken = (uint32_t)found;
    if (nodesNeeded(tree, taken) > spares->count) {
        return -ENOMEM;
    }
    grow(tree, spares, taken);
    struct IdNode *path[ID_TREE_LEVELS];
    unsigned depth = 0;
    struct IdNode *node = tree->root;
    while (node->shift != 0) {
        path[depth++] = node;
        unsigned slot = slotOf(node, taken);
        struct IdNode *below = node->slots[slot];
        if (below == nullptr) {
            below = idNodesPop(spares);
            below->shift = node->shift - ID_NODE_BITS;
            setSlot(node, slot, below);
            node->used++;
        }
        node = below;
    }
    setSlot(node, slotOf(node, taken), value);
    node->used++;
    node->full |= 1ull << slotOf(node, taken);
    while (node->full == UINT64_MAX && depth > 0) {
        node = path[--depth];
        node->full |= 1ull << slotOf(node, taken);
    }
    *id = taken;
    return 0;
}

bool idTreeSet(struct IdTree *tree, uint32_t id, void *value) {
    struct IdNode *path[ID_TREE_LEVELS];
    unsigned depth;
    struct IdNode *node = takenNode(tree, id, path, &depth);
    if (node == nullptr) {
        return false;
    }
    setSlot(node, slotOf(node, id), value);
    return true;
}

void *idTreeFind(const struct IdTree *tree, uint32_t id) {
    const struct IdNode *node = __atomic_load_n(&tree->root, __ATOMIC_ACQUIRE);
    if (node == nullptr || !reaches(node, id)) {
        return nullptr;
    }
    while (node != nullptr && node->shift != 0) {
        node = __atomic_load_n(&node->slots[slotOf(node, id)], __ATOMIC_ACQUIRE);
    }
    return node != nullptr ? __atomic_load_n(&node->slots[slotOf(node, id)], __ATOMIC_ACQUIRE) : nullptr;
}

bool idTreeRelease(struct IdTree *tree, struct IdNodes *freed, uint32_t id) {
    struct IdNode *path[ID_TREE_LEVELS];
    unsigned depth;
    if (takenNode(tree, id, path, &depth) == nullptr) {
        return false;
    }
    // Up from the lowest: the slot emptied where what was below it is gone, its mark cleared either way.
    bool gone = true;
    while (depth > 0) {
        struct IdNode *node = path[--depth];
        node->full &= ~(1ull << slotOf(node, id));
        if (!gone) {
            continue;
        }
        setSlot(node, slotOf(node, id), nullptr);
        node->used--;
        gone = node->used == 0;
        if (gone) {
            if (depth == 0) {
                setRoot(tree, nullptr);
            }
            idNodesPush(freed, node);
        }
    }
    return true;
}
