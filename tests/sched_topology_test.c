#include "lib/bitmap.h"
#include "sched/topology.h"
#include "test.h"

#include <stdlib.h>

static size_t allocations;
static bool refuse;

static void *allocate(void *, size_t size) {
    allocations++;
    return refuse ? nullptr : calloc(1, size);
}

static bool holds(const uint64_t *map, size_t possible, const size_t cores[], size_t count) {
    if (bitmapCount(map, possible) != count) {
        return false;
    }
    for (size_t index = 0; index < count; index++) {
        if (!bitmapTest(map, cores[index])) {
            return false;
        }
    }
    return true;
}

#define HOLDS(map, possible, ...)                                                                                      \
    holds((map), (possible), (const size_t[]){__VA_ARGS__}, sizeof((const size_t[]){__VA_ARGS__}) / sizeof(size_t))

// 4 cores of 2 threads, numbered primaries first as an MADT lists them (core n % 4, thread n / 4); cores 0-1 share
// one last-level cache, cores 2-3 another, as two core complexes.
static const struct SchedPlace TWO_CACHES[] = {
    {.core = 0, .cache = 0, .online = true}, {.core = 1, .cache = 0, .online = true},
    {.core = 2, .cache = 8, .online = true}, {.core = 3, .cache = 8, .online = true},
    {.core = 0, .cache = 0, .online = true}, {.core = 1, .cache = 0, .online = true},
    {.core = 2, .cache = 8, .online = true}, {.core = 3, .cache = 8, .online = true},
};

TEST(eachCoreKnowsItsSiblingsAndItsCache) {
    refuse = false;
    struct SchedTopology topology;
    CHECK(schedTopologyBuild(&topology, TWO_CACHES, 8, allocate, nullptr));
    CHECK(HOLDS(topology.siblings[0], 8, 0, 4));
    CHECK(HOLDS(topology.siblings[5], 8, 1, 5));
    CHECK(HOLDS(topology.caches[0]->cores, 8, 0, 1, 4, 5));
    CHECK(HOLDS(topology.caches[7]->cores, 8, 2, 3, 6, 7));
    CHECK_EQUAL(topology.caches[1]->id, 0u);
    CHECK_EQUAL(topology.caches[6]->id, 8u);
    CHECK_EQUAL(topology.caches[6]->size, 4u);
    CHECK(topology.smt);
    CHECK(HOLDS(topology.online, 8, 0, 1, 2, 3, 4, 5, 6, 7));
    free(topology.memory);
}

// One map a cache and one a core, shared by their members: the test that two cores share one is a comparison.
TEST(coresSharingACacheShareItsMap) {
    refuse = false;
    struct SchedTopology topology;
    CHECK(schedTopologyBuild(&topology, TWO_CACHES, 8, allocate, nullptr));
    CHECK(topology.caches[0] == topology.caches[5]);
    CHECK(topology.caches[0] != topology.caches[2]);
    CHECK(topology.siblings[3] == topology.siblings[7]);
    CHECK(topology.siblings[3] != topology.siblings[2]);
    CHECK(schedSharesCache(&topology, 1, 4));
    CHECK(!schedSharesCache(&topology, 1, 6));
    free(topology.memory);
}

// A core not online is in no map and has none, the first one included: its sibling and cache-mates lead without it.
TEST(aCoreOfflineIsInNoMap) {
    refuse = false;
    struct SchedPlace places[8];
    for (size_t index = 0; index < 8; index++) {
        places[index] = TWO_CACHES[index];
    }
    places[0].online = false;
    struct SchedTopology topology;
    CHECK(schedTopologyBuild(&topology, places, 8, allocate, nullptr));
    CHECK(topology.caches[0] == nullptr && topology.siblings[0] == nullptr);
    CHECK(HOLDS(topology.siblings[4], 8, 4));
    CHECK(HOLDS(topology.caches[1]->cores, 8, 1, 4, 5));
    CHECK(!schedSharesCache(&topology, 0, 4));
    CHECK(schedSharesCache(&topology, 4, 1));
    CHECK(HOLDS(topology.online, 8, 1, 2, 3, 4, 5, 6, 7));
    free(topology.memory);
}

// One allocation for all of it, so a refusal leaves nothing to free.
TEST(theTopologyIsOneAllocation) {
    refuse = false;
    allocations = 0;
    struct SchedTopology topology;
    CHECK(schedTopologyBuild(&topology, TWO_CACHES, 8, allocate, nullptr));
    CHECK_EQUAL(allocations, 1u);
    free(topology.memory);
    refuse = true;
    CHECK(!schedTopologyBuild(&topology, TWO_CACHES, 8, allocate, nullptr));
    refuse = false;
}

// Past one word of cores: 130, each its own core, 65 to a cache.
TEST(mapsSpanSeveralWords) {
    refuse = false;
    static struct SchedPlace places[130];
    for (uint32_t index = 0; index < 130; index++) {
        places[index] = (struct SchedPlace){.core = index, .cache = index / 65, .online = true};
    }
    struct SchedTopology topology;
    CHECK(schedTopologyBuild(&topology, places, 130, allocate, nullptr));
    CHECK_EQUAL(bitmapCount(topology.caches[129]->cores, 130), 65u);
    CHECK(bitmapTest(topology.caches[129]->cores, 65) && !bitmapTest(topology.caches[129]->cores, 64));
    CHECK_EQUAL(bitmapCount(topology.caches[0]->cores, 130), 65u);
    CHECK_EQUAL(topology.caches[0]->size, 65u);
    CHECK(!topology.smt);
    CHECK_EQUAL(bitmapCount(topology.online, 130), 130u);
    for (size_t core = 0; core < 130; core++) {
        CHECK(HOLDS(topology.siblings[core], 130, core));
    }
    free(topology.memory);
}
