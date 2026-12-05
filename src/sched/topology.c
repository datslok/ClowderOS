#include "sched/topology.h"

#include "lib/bitmap.h"

// The lowest online core sharing number's cache (byCache) or core: the one whose map number joins; number itself
// when none before it does.
static unsigned leader(const struct SchedPlace places[], unsigned number, bool byCache) {
    for (unsigned other = 0; other < number; other++) {
        bool same = byCache ? places[other].cache == places[number].cache : places[other].core == places[number].core;
        if (places[other].online && same) {
            return other;
        }
    }
    return number;
}

bool schedTopologyBuild(struct SchedTopology *topology, const struct SchedPlace places[], unsigned possible,
                        SchedAllocate *allocate, void *context) {
    size_t mapSize = bitmapWords(possible) * sizeof(uint64_t);
    size_t cacheSize = sizeof(struct SchedCache) + mapSize;
    size_t cacheCount = 0;
    size_t coreCount = 0;
    for (unsigned number = 0; number < possible; number++) {
        if (places[number].online) {
            cacheCount += leader(places, number, true) == number;
            coreCount += leader(places, number, false) == number;
        }
    }
    size_t pointers = 2 * possible * sizeof(void *);
    char *memory = allocate(context, pointers + mapSize + cacheCount * cacheSize + coreCount * mapSize);
    if (memory == nullptr) {
        return false;
    }
    *topology = (struct SchedTopology){
        .possible = possible,
        .caches = (struct SchedCache **)memory,
        .siblings = (const uint64_t **)(memory + possible * sizeof(void *)),
        .online = (const uint64_t *)(memory + pointers),
        .memory = memory,
    };
    uint64_t *online = (uint64_t *)(memory + pointers);
    char *next = memory + pointers + mapSize;
    for (unsigned number = 0; number < possible; number++) {
        if (!places[number].online) {
            continue;
        }
        bitmapSet(online, number);
        unsigned cacheLeader = leader(places, number, true);
        if (cacheLeader == number) {
            topology->caches[number] = (struct SchedCache *)next;
            topology->caches[number]->id = places[number].cache;
            next += cacheSize;
        } else {
            topology->caches[number] = topology->caches[cacheLeader];
        }
        bitmapSet(topology->caches[number]->cores, number);
        topology->caches[number]->size++;
        unsigned coreLeader = leader(places, number, false);
        uint64_t *siblings = coreLeader == number ? (uint64_t *)next : (uint64_t *)topology->siblings[coreLeader];
        next += coreLeader == number ? mapSize : 0;
        bitmapSet(siblings, number);
        topology->siblings[number] = siblings;
        topology->smt |= coreLeader != number;
    }
    return true;
}
