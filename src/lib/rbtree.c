#include "lib/rbtree.h"

// The rules: every node red or black, the root black, no red node with a red child, and every path from a node down
// to a missing child through the same number of black nodes. Together they keep the longest path at most twice the
// shortest. Insert and erase are the textbook's (Cormen et al., "Introduction to Algorithms", chapter 13), with
// nullptr for a missing child instead of a shared sentinel node.

static constexpr uintptr_t RED = 1;

struct RbNode *rbParent(const struct RbNode *node) {
    return (struct RbNode *)(node->parentAndColour & ~RED);
}

bool rbIsRed(const struct RbNode *node) {
    return node != nullptr && (node->parentAndColour & RED) != 0;
}

static void setParent(struct RbNode *node, struct RbNode *parent) {
    node->parentAndColour = (uintptr_t)parent | (node->parentAndColour & RED);
}

static void setRed(struct RbNode *node, bool red) {
    node->parentAndColour = (node->parentAndColour & ~RED) | (red ? RED : 0);
}

// Puts replacement where child was under parent, the root for no parent.
static void replaceChild(struct RbTree *tree, struct RbNode *parent, struct RbNode *child, struct RbNode *replacement) {
    if (parent == nullptr) {
        tree->root = replacement;
    } else if (parent->left == child) {
        parent->left = replacement;
    } else {
        parent->right = replacement;
    }
}

// Turns the edge between node and its child on one side: the child takes node's place, node becomes its child on the
// other side, the child's inner subtree moves across. The pair's subtree holds the same nodes, so only the two values
// change: node's first, as it is now below.
static void rotate(struct RbTree *tree, struct RbNode *node, bool toLeft, RbUpdate *update) {
    struct RbNode *parent = rbParent(node);
    struct RbNode *child = toLeft ? node->right : node->left;
    struct RbNode *inner = toLeft ? child->left : child->right;
    if (toLeft) {
        node->right = inner;
        child->left = node;
    } else {
        node->left = inner;
        child->right = node;
    }
    if (inner != nullptr) {
        setParent(inner, node);
    }
    setParent(child, parent);
    replaceChild(tree, parent, node, child);
    setParent(node, child);
    if (update != nullptr) {
        update(node);
        update(child);
    }
}

// Every node from node up to the root recomputed: O(log n). No early stop where a value comes out unchanged, until
// measuring shows the walk matters.
static void updateUp(struct RbNode *node, RbUpdate *update) {
    if (update == nullptr) {
        return;
    }
    for (; node != nullptr; node = rbParent(node)) {
        update(node);
    }
}

void rbInsert(struct RbTree *tree, struct RbNode *node, struct RbNode *parent, struct RbNode **link, RbUpdate *update) {
    node->left = nullptr;
    node->right = nullptr;
    node->parentAndColour = (uintptr_t)parent | RED;
    *link = node;
    updateUp(node, update);
    // A red node under a red parent. A red uncle: both turn black, the grandparent red, and the problem moves up two
    // levels. A black uncle: at most two rotations end it.
    while (rbIsRed(parent = rbParent(node))) {
        struct RbNode *grandparent = rbParent(parent);
        bool parentIsLeft = parent == grandparent->left;
        struct RbNode *uncle = parentIsLeft ? grandparent->right : grandparent->left;
        if (rbIsRed(uncle)) {
            setRed(parent, false);
            setRed(uncle, false);
            setRed(grandparent, true);
            node = grandparent;
            continue;
        }
        if (node == (parentIsLeft ? parent->right : parent->left)) {
            rotate(tree, parent, parentIsLeft, update);
            node = parent;
            parent = rbParent(node);
        }
        setRed(parent, false);
        setRed(grandparent, true);
        rotate(tree, grandparent, !parentIsLeft, update);
    }
    setRed(tree->root, false);
}

// After a black node left the path through parent's child (nullptr for none): that path is one black short. A red
// sibling is turned black first; a black sibling with black children turns red and the shortage moves up; one with a
// red child ends it in at most two rotations.
static void fixShortPath(struct RbTree *tree, struct RbNode *child, struct RbNode *parent, RbUpdate *update) {
    while (child != tree->root && !rbIsRed(child)) {
        bool childIsLeft = child == parent->left;
        struct RbNode *sibling = childIsLeft ? parent->right : parent->left;
        if (rbIsRed(sibling)) {
            setRed(sibling, false);
            setRed(parent, true);
            rotate(tree, parent, childIsLeft, update);
            sibling = childIsLeft ? parent->right : parent->left;
        }
        struct RbNode *near = childIsLeft ? sibling->left : sibling->right;
        struct RbNode *far = childIsLeft ? sibling->right : sibling->left;
        if (!rbIsRed(near) && !rbIsRed(far)) {
            setRed(sibling, true);
            child = parent;
            parent = rbParent(child);
            continue;
        }
        if (!rbIsRed(far)) {
            setRed(near, false);
            setRed(sibling, true);
            rotate(tree, sibling, !childIsLeft, update);
            sibling = childIsLeft ? parent->right : parent->left;
            far = childIsLeft ? sibling->right : sibling->left;
        }
        setRed(sibling, rbIsRed(parent));
        setRed(parent, false);
        setRed(far, false);
        rotate(tree, parent, childIsLeft, update);
        child = tree->root;
    }
    if (child != nullptr) {
        setRed(child, false);
    }
}

static struct RbNode *leftmost(struct RbNode *node) {
    while (node->left != nullptr) {
        node = node->left;
    }
    return node;
}

static struct RbNode *rightmost(struct RbNode *node) {
    while (node->right != nullptr) {
        node = node->right;
    }
    return node;
}

void rbErase(struct RbTree *tree, struct RbNode *node, RbUpdate *update) {
    // The node that leaves its place, its child that moves up, and that child's new parent.
    struct RbNode *child = nullptr;
    struct RbNode *parent = nullptr;
    bool removedBlack = false;
    if (node->left == nullptr || node->right == nullptr) {
        child = node->left != nullptr ? node->left : node->right;
        parent = rbParent(node);
        removedBlack = !rbIsRed(node);
        replaceChild(tree, parent, node, child);
        if (child != nullptr) {
            setParent(child, parent);
        }
    } else {
        // Two children: the next node in order, which has no left child, leaves its place and takes node's, colour
        // and all.
        struct RbNode *successor = leftmost(node->right);
        child = successor->right;
        removedBlack = !rbIsRed(successor);
        if (rbParent(successor) == node) {
            parent = successor;
        } else {
            parent = rbParent(successor);
            parent->left = child;
            if (child != nullptr) {
                setParent(child, parent);
            }
            successor->right = node->right;
            setParent(node->right, successor);
        }
        successor->left = node->left;
        setParent(node->left, successor);
        replaceChild(tree, rbParent(node), node, successor);
        successor->parentAndColour = node->parentAndColour;
    }
    // parent is the lowest node whose subtree changed; the path up passes the successor in its new place.
    updateUp(parent, update);
    if (removedBlack) {
        fixShortPath(tree, child, parent, update);
    }
}

struct RbNode *rbFirst(const struct RbTree *tree) {
    return tree->root != nullptr ? leftmost(tree->root) : nullptr;
}

struct RbNode *rbLast(const struct RbTree *tree) {
    return tree->root != nullptr ? rightmost(tree->root) : nullptr;
}

struct RbNode *rbNext(const struct RbNode *node) {
    if (node->right != nullptr) {
        return leftmost(node->right);
    }
    struct RbNode *parent = rbParent(node);
    while (parent != nullptr && node == parent->right) {
        node = parent;
        parent = rbParent(node);
    }
    return parent;
}

struct RbNode *rbPrevious(const struct RbNode *node) {
    if (node->left != nullptr) {
        return rightmost(node->left);
    }
    struct RbNode *parent = rbParent(node);
    while (parent != nullptr && node == parent->left) {
        node = parent;
        parent = rbParent(node);
    }
    return parent;
}
