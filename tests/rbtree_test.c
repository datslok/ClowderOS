#include "lib/random.h"
#include "lib/rbtree.h"
#include "test.h"

#include <string.h>

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

// A test item: a key, and two values kept by the update callback, the subtree's size and its largest key.
struct Item {
    uint64_t key;
    struct RbNode node;
    uint32_t size;
    uint64_t largest;
};

static struct Item *itemOf(const struct RbNode *node) {
    return RB_ENTRY(node, struct Item, node);
}

static uint32_t sizeOf(const struct RbNode *node) {
    return node != nullptr ? itemOf(node)->size : 0;
}

static uint64_t largestOf(const struct RbNode *node) {
    return node != nullptr ? itemOf(node)->largest : 0;
}

static unsigned updates;

static void update(struct RbNode *node) {
    struct Item *item = itemOf(node);
    item->size = 1 + sizeOf(node->left) + sizeOf(node->right);
    uint64_t largest = item->key;
    largest = largestOf(node->left) > largest ? largestOf(node->left) : largest;
    item->largest = largestOf(node->right) > largest ? largestOf(node->right) : largest;
    updates++;
}

// By key, equal keys to the right, as a caller walks down.
static void insert(struct RbTree *tree, struct Item *item) {
    struct RbNode *parent = nullptr;
    struct RbNode **link = &tree->root;
    while (*link != nullptr) {
        parent = *link;
        link = item->key < itemOf(parent)->key ? &parent->left : &parent->right;
    }
    *item = (struct Item){.key = item->key};
    rbInsert(tree, &item->node, parent, link, update);
}

// Every rule below node, checked; returns its black height, every path's count of black nodes, the same on every path.
static unsigned checkBelow(const struct RbNode *node, const struct RbNode *parent, uint64_t low, uint64_t high,
                           unsigned depth, unsigned *deepest) {
    if (node == nullptr) {
        *deepest = depth > *deepest ? depth : *deepest;
        return 1;
    }
    REQUIRE_EQUAL(rbParent(node), parent);
    const struct Item *item = itemOf(node);
    REQUIRE(item->key >= low && item->key <= high);
    if (rbIsRed(node)) {
        REQUIRE(!rbIsRed(node->left) && !rbIsRed(node->right));
    }
    unsigned left = checkBelow(node->left, node, low, item->key, depth + 1, deepest);
    unsigned right = checkBelow(node->right, node, item->key, high, depth + 1, deepest);
    REQUIRE_EQUAL(left, right);
    REQUIRE_EQUAL(item->size, 1 + sizeOf(node->left) + sizeOf(node->right));
    uint64_t largest = item->key;
    largest = largestOf(node->left) > largest ? largestOf(node->left) : largest;
    largest = largestOf(node->right) > largest ? largestOf(node->right) : largest;
    REQUIRE_EQUAL(item->largest, largest);
    return left + (rbIsRed(node) ? 0 : 1);
}

// The tree holds keys[0..count), sorted, in order both ways, and keeps every rule; depth at most 2 log2(n + 1).
static void check(const struct RbTree *tree, const uint64_t *keys, uint32_t count) {
    REQUIRE(!rbIsRed(tree->root));
    unsigned deepest = 0;
    checkBelow(tree->root, nullptr, 0, UINT64_MAX, 0, &deepest);
    REQUIRE_EQUAL(sizeOf(tree->root), count);
    unsigned bound = 0;
    while ((1ull << bound) < (uint64_t)count + 1) {
        bound++;
    }
    REQUIRE(deepest <= 2 * bound);
    const struct RbNode *node = rbFirst(tree);
    for (uint32_t index = 0; index < count; index++, node = rbNext(node)) {
        REQUIRE(node != nullptr);
        REQUIRE_EQUAL(itemOf(node)->key, keys[index]);
    }
    REQUIRE_EQUAL(node, nullptr);
    node = rbLast(tree);
    for (uint32_t index = count; index > 0; index--, node = rbPrevious(node)) {
        REQUIRE(node != nullptr);
        REQUIRE_EQUAL(itemOf(node)->key, keys[index - 1]);
    }
    REQUIRE_EQUAL(node, nullptr);
}

TEST(anEmptyTreeHasNoNodes) {
    struct RbTree tree = {};
    CHECK_EQUAL(rbFirst(&tree), nullptr);
    CHECK_EQUAL(rbLast(&tree), nullptr);
    check(&tree, nullptr, 0);
}

TEST(rbEntryFindsTheStructHoldingANode) {
    struct Item item = {.key = 7};
    CHECK_EQUAL(itemOf(&item.node), &item);
}

// Keys in order are the worst case for a plain search tree, a list 1023 deep; balanced, at most 20.
TEST(keysInOrderStayBalanced) {
    static struct Item items[1023];
    static uint64_t keys[COUNT(items)];
    struct RbTree tree = {};
    for (uint32_t index = 0; index < COUNT(items); index++) {
        items[index].key = keys[index] = index;
        insert(&tree, &items[index]);
        check(&tree, keys, index + 1);
    }
    for (uint32_t index = COUNT(items); index > 0; index--) {
        rbErase(&tree, &items[index - 1].node, update);
        check(&tree, keys, index - 1);
    }
}

// Erased from the root down, each time the node with two children, whose successor takes its place.
TEST(erasingTheRootEachTimeEmptiesTheTree) {
    static struct Item items[255];
    static uint64_t keys[COUNT(items)];
    struct RbTree tree = {};
    for (uint32_t index = 0; index < COUNT(items); index++) {
        items[index].key = index * 2;
        insert(&tree, &items[index]);
    }
    for (uint32_t left = COUNT(items); left > 0; left--) {
        uint64_t gone = itemOf(tree.root)->key;
        rbErase(&tree, tree.root, update);
        uint32_t kept = 0;
        for (const struct RbNode *node = rbFirst(&tree); node != nullptr; node = rbNext(node)) {
            keys[kept++] = itemOf(node)->key;
            REQUIRE(itemOf(node)->key != gone);
        }
        REQUIRE_EQUAL(kept, left - 1);
        check(&tree, keys, kept);
    }
    CHECK_EQUAL(tree.root, nullptr);
}

// Equal keys are kept, side by side in key order.
TEST(equalKeysAreAllKept) {
    static struct Item items[64];
    static uint64_t keys[COUNT(items)];
    struct RbTree tree = {};
    for (uint32_t index = 0; index < COUNT(items); index++) {
        items[index].key = index % 4;
        insert(&tree, &items[index]);
    }
    for (uint32_t index = 0; index < COUNT(items); index++) {
        keys[index] = index / 16;
    }
    check(&tree, keys, COUNT(items));
}

// The sorted keys of the items marked in the tree.
static uint32_t keysIn(const struct Item *items, const bool *inTree, uint32_t count, uint64_t *keys) {
    uint32_t kept = 0;
    for (uint32_t index = 0; index < count; index++) {
        if (inTree[index]) {
            keys[kept++] = items[index].key;
        }
    }
    for (uint32_t index = 1; index < kept; index++) {
        for (uint32_t place = index; place > 0 && keys[place - 1] > keys[place]; place--) {
            uint64_t swapped = keys[place];
            keys[place] = keys[place - 1];
            keys[place - 1] = swapped;
        }
    }
    return kept;
}

// 20000 random inserts and erases over 500 items, keys drawn from a small range so equal keys come up; every rule
// and both values checked after each, against a sorted array.
TEST(randomInsertsAndErasesKeepEveryRule) {
    static struct Item items[500];
    static bool inTree[COUNT(items)];
    static uint64_t keys[COUNT(items)];
    memset(inTree, 0, sizeof(inTree));
    struct Random random;
    const uint8_t seed[RANDOM_SEED_SIZE] = {1};
    randomSeed(&random, seed);
    struct RbTree tree = {};
    for (unsigned step = 0; step < 20000; step++) {
        uint32_t index = (uint32_t)randomBelow(&random, COUNT(items));
        if (inTree[index]) {
            rbErase(&tree, &items[index].node, update);
        } else {
            items[index].key = randomBelow(&random, 2000);
            insert(&tree, &items[index]);
        }
        inTree[index] = !inTree[index];
        uint32_t count = keysIn(items, inTree, COUNT(items), keys);
        check(&tree, keys, count);
    }
}

// The update runs only on the nodes whose subtree changed: O(log n) of them, not the whole tree.
TEST(anInsertUpdatesOnlyItsPath) {
    static struct Item items[1023];
    struct RbTree tree = {};
    unsigned most = 0;
    for (uint32_t index = 0; index < COUNT(items); index++) {
        items[index].key = index * 7919 % 1024;
        updates = 0;
        insert(&tree, &items[index]);
        most = updates > most ? updates : most;
    }
    CHECK(most <= 3 * 20);
    updates = 0;
    rbErase(&tree, tree.root, update);
    CHECK(updates <= 3 * 20);
}
