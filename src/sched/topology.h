// Which cores share what, for placing threads (docs/research/SCHEDULER.md): Linux's sched domains at the two levels
// placement reads, a core's threads (SMT) and its last-level cache (MC, Linux's sd_llc). Built once every core is up,
// as Linux's sched_init_smp, from each core's place (smp/topology.h). Pure: memory comes from the caller.
#pragma once

#include <stddef.h>
#include <stdint.h>

// A core's place: its own core (the APIC ID above the thread bits) and its last-level cache's ID; only cores online
// are placed.
struct SchedPlace {
    uint32_t core;
    uint32_t cache;
    bool online;
};

// A last-level cache, shared by its cores as Linux's sched_domain_shared.
struct SchedCache {
    uint32_t id;
    // Its cores, Linux's sd_llc_size.
    unsigned size;
    // Some core under it has all its threads idle, Linux's has_idle_cores: set as a core's last thread idles, cleared
    // by a wake's scan finding none (sched/place.h). A hint, read and written without a lock.
    bool hasIdleCores;
    // Its cores by number, possible bits.
    uint64_t cores[];
};

struct SchedTopology {
    unsigned possible;
    // By core number: its cache, and its core's threads (possible bits), each shared by the cores it holds; nullptr
    // for a core not online.
    struct SchedCache **caches;
    const uint64_t **siblings;
    // The cores online (possible bits), Linux's cpu_online_mask: the whole machine's span, balanced last.
    const uint64_t *online;
    // Some core has more than one thread online, Linux's sched_smt_active.
    bool smt;
    // The one allocation holding all of it.
    void *memory;
};

// Zeroed memory, nullptr when it runs out.
typedef void *SchedAllocate(void *context, size_t size);

// The topology of possible cores from their places, in one allocation; false when it is refused. Quadratic in the
// cores, as Linux's set_cpu_sibling_map: once, at boot.
bool schedTopologyBuild(struct SchedTopology *topology, const struct SchedPlace places[], unsigned possible,
                        SchedAllocate *allocate, void *context);

// Linux's cpus_share_cache: both online, under one last-level cache.
static inline bool schedSharesCache(const struct SchedTopology *topology, unsigned one, unsigned other) {
    return topology->caches[one] != nullptr && topology->caches[one] == topology->caches[other];
}
