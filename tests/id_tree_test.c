// The ID tree (lib/id_tree.h) against a plain array of what is taken, every node counted, so a leak or a node freed
// twice shows.
#include "lib/errno.h"
#include "lib/id_tree.h"
#include "test.h"

#include <stdlib.h>

static constexpr uint32_t ANY = UINT32_MAX;

static int nodesLive;

static void freeNodes(struct IdNodes *nodes) {
    for (struct IdNode *node = idNodesPop(nodes); node != nullptr; node = idNodesPop(nodes)) {
        nodesLive--;
        free(node);
    }
}

static void addNodes(struct IdNodes *nodes, unsigned count) {
    for (unsigned index = 0; index < count; index++) {
        struct IdNode *node = calloc(1, sizeof(*node));
        REQUIRE(node != nullptr);
        nodesLive++;
        idNodesPush(nodes, node);
    }
}

// The first free ID from first to last, or the error; the nodes given one at a time, as the kernel's callers do.
static int64_t take(struct IdTree *tree, void *value, uint32_t first, uint32_t last) {
    struct IdNodes spares = {};
    uint32_t id = 0;
    int error = idTreeTake(tree, &spares, value, first, last, &id);
    while (error == -ENOMEM) {
        REQUIRE(spares.count < ID_TREE_MOST_NODES);
        addNodes(&spares, 1);
        error = idTreeTake(tree, &spares, value, first, last, &id);
    }
    // Asked for one at a time, none is left over.
    CHECK_EQUAL(spares.count, 0u);
    freeNodes(&spares);
    return error != 0 ? error : (int64_t)id;
}

static bool release(struct IdTree *tree, uint32_t id) {
    struct IdNodes freed = {};
    bool taken = idTreeRelease(tree, &freed, id);
    freeNodes(&freed);
    return taken;
}

TEST(idsAreGivenInOrderAndFoundAgain) {
    struct IdTree tree = {};
    nodesLive = 0;
    static char values[5000];
    for (uint32_t id = 1; id < 5000; id++) {
        REQUIRE_EQUAL(take(&tree, &values[id], 1, ANY), (int64_t)id);
    }
    for (uint32_t id = 1; id < 5000; id++) {
        REQUIRE_EQUAL(idTreeFind(&tree, id), (void *)&values[id]);
    }
    CHECK_EQUAL(idTreeFind(&tree, 0), nullptr);
    CHECK_EQUAL(idTreeFind(&tree, 5000), nullptr);
    CHECK_EQUAL(idTreeFind(&tree, 64 * 64 * 64 + 1), nullptr);
    CHECK_EQUAL(idTreeFind(&tree, ANY), nullptr);
    // 79 leaves (4999 / 64, rounded up), 2 above them, the root.
    CHECK_EQUAL(nodesLive, 82);
    for (uint32_t id = 1; id < 5000; id++) {
        REQUIRE(release(&tree, id));
    }
    CHECK_EQUAL(nodesLive, 0);
    CHECK_EQUAL(tree.root, nullptr);
}

// The one free ID among 64^3, wherever it is, from any start below it; none from a start above.
TEST(aFullTreesOneFreeIdIsFound) {
    struct IdTree tree = {};
    nodesLive = 0;
    static constexpr uint32_t COUNT = 64 * 64 * 64;
    for (uint32_t id = 0; id < COUNT; id++) {
        REQUIRE_EQUAL(take(&tree, nullptr, id, COUNT - 1), (int64_t)id);
    }
    CHECK_EQUAL(take(&tree, nullptr, 0, COUNT - 1), (int64_t)-ENOSPC);
    const uint32_t places[] = {0, 63, 64, 4095, 4096, 100'000, COUNT - 1};
    for (size_t index = 0; index < sizeof(places) / sizeof(places[0]); index++) {
        uint32_t place = places[index];
        REQUIRE(release(&tree, place));
        CHECK_EQUAL(take(&tree, nullptr, place + 1, COUNT - 1), (int64_t)-ENOSPC);
        CHECK_EQUAL(take(&tree, nullptr, place / 2, COUNT - 1), (int64_t)place);
    }
    // The marks keep the search from walking every full branch: without them its answers are the same, only slower.
    CHECK_EQUAL(tree.root->full, UINT64_MAX);
    // Full, it grows: the old root, full, stays marked so in the new one.
    CHECK_EQUAL(take(&tree, nullptr, 0, ANY), (int64_t)COUNT);
    CHECK_EQUAL(tree.root->full, 1ull);
    CHECK_EQUAL(take(&tree, nullptr, 0, ANY), (int64_t)COUNT + 1);
    for (uint32_t id = 0; id < COUNT + 2; id++) {
        REQUIRE(release(&tree, id));
    }
    CHECK_EQUAL(nodesLive, 0);
}

// last is the last allowed, taken by none past it even where the tree has room.
TEST(noIdPastTheLastIsGiven) {
    struct IdTree tree = {};
    CHECK_EQUAL(take(&tree, nullptr, 5, 6), 5);
    CHECK_EQUAL(take(&tree, nullptr, 5, 6), 6);
    CHECK_EQUAL(take(&tree, nullptr, 5, 6), (int64_t)-ENOSPC);
    CHECK_EQUAL(take(&tree, nullptr, 7, 6), (int64_t)-ENOSPC);
    CHECK(release(&tree, 5));
    CHECK(release(&tree, 6));
}

// The worst case of nodes: a one-level tree grown to hold the last 32-bit ID. One short, nothing changes.
TEST(tooFewNodesChangeNothing) {
    struct IdTree tree = {};
    nodesLive = 0;
    char value;
    CHECK_EQUAL(take(&tree, &value, 3, 3), 3);
    CHECK_EQUAL(nodesLive, 1);
    struct IdNodes spares = {};
    addNodes(&spares, ID_TREE_MOST_NODES - 1);
    uint32_t id = 77;
    CHECK_EQUAL(idTreeTake(&tree, &spares, &value, ANY, ANY, &id), -ENOMEM);
    CHECK_EQUAL(id, 77u);
    CHECK_EQUAL(spares.count, ID_TREE_MOST_NODES - 1);
    CHECK_EQUAL(idTreeFind(&tree, 3), (void *)&value);
    addNodes(&spares, 1);
    CHECK_EQUAL(idTreeTake(&tree, &spares, &value, ANY, ANY, &id), 0);
    CHECK_EQUAL(id, ANY);
    CHECK_EQUAL(spares.count, 0u);
    CHECK_EQUAL(idTreeFind(&tree, ANY), (void *)&value);
    CHECK_EQUAL(idTreeFind(&tree, 3), (void *)&value);
    CHECK_EQUAL(take(&tree, &value, ANY, ANY), (int64_t)-ENOSPC);
    CHECK(release(&tree, 3));
    CHECK_EQUAL(idTreeFind(&tree, ANY), (void *)&value);
    CHECK(release(&tree, ANY));
    CHECK_EQUAL(nodesLive, 0);
}

// Taken with no value yet: found by none, given to none other, until set.
TEST(anIdIsTakenBeforeItsValueIsSet) {
    struct IdTree tree = {};
    char value;
    CHECK_EQUAL(take(&tree, nullptr, 1, ANY), 1);
    CHECK_EQUAL(idTreeFind(&tree, 1), nullptr);
    CHECK_EQUAL(take(&tree, nullptr, 1, ANY), 2);
    CHECK(idTreeSet(&tree, 1, &value));
    CHECK_EQUAL(idTreeFind(&tree, 1), (void *)&value);
    CHECK(!idTreeSet(&tree, 3, &value));
    CHECK(!idTreeSet(&tree, 1000, &value));
    CHECK_EQUAL(idTreeFind(&tree, 3), nullptr);
    CHECK(release(&tree, 1));
    CHECK_EQUAL(idTreeFind(&tree, 1), nullptr);
    CHECK(!release(&tree, 1));
    CHECK(!release(&tree, 1000));
    CHECK(release(&tree, 2));
}

static constexpr uint32_t RANDOM_IDS = 9000;

static uint32_t firstFree(const void *const *taken, uint32_t from) {
    while (from < RANDOM_IDS && taken[from] != nullptr) {
        from++;
    }
    return from;
}

TEST(randomTakesAndReleasesMatchAnArray) {
    struct IdTree tree = {};
    nodesLive = 0;
    static const void *taken[RANDOM_IDS];
    static char values[RANDOM_IDS];
    uint64_t state = 12345;
    for (unsigned step = 0; step < 60'000; step++) {
        // Knuth's MMIX generator, its high bits.
        state = state * 6364136223846793005u + 1442695040888963407u;
        uint32_t id = (uint32_t)(state >> 33) % RANDOM_IDS;
        // Filling for a while, then emptying, so leaves fill and empty whole.
        bool filling = step / 15'000 % 2 == 0;
        if ((state >> 60) < (filling ? 13u : 3u)) {
            uint32_t wanted = firstFree(taken, id);
            int64_t got = take(&tree, &values[id], id, RANDOM_IDS - 1);
            REQUIRE_EQUAL(got, wanted < RANDOM_IDS ? (int64_t)wanted : (int64_t)-ENOSPC);
            if (got >= 0) {
                taken[got] = &values[id];
            }
        } else {
            REQUIRE_EQUAL(release(&tree, id), taken[id] != nullptr);
            taken[id] = nullptr;
        }
        REQUIRE_EQUAL((const void *)idTreeFind(&tree, id), taken[id]);
    }
    for (uint32_t id = 0; id < RANDOM_IDS; id++) {
        REQUIRE_EQUAL((const void *)idTreeFind(&tree, id), taken[id]);
        REQUIRE_EQUAL(release(&tree, id), taken[id] != nullptr);
        taken[id] = nullptr;
    }
    CHECK_EQUAL(nodesLive, 0);
}
