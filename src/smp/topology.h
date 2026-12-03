// Which cores share a core (threads), a die, a package, as Linux's arch/x86/kernel/cpu/topology*.c
// (docs/research/SMP.md): each level owns a field of the APIC ID, its width from the boot core's CPUID, so every
// core's place follows from its APIC ID alone. Pure: CPUID comes through the caller, so tests give simulated CPUs.
#pragma once

#include "arch/cpu.h"
#include "log/log.h"

#include <stddef.h>
#include <stdint.h>

// Linux's domains, smallest first.
enum TopologyLevel : uint8_t {
    TOPOLOGY_THREAD,
    TOPOLOGY_CORE,
    TOPOLOGY_MODULE,
    TOPOLOGY_TILE,
    TOPOLOGY_DIE,
    TOPOLOGY_DIE_GROUP,
    TOPOLOGY_PACKAGE,
    TOPOLOGY_LEVELS,
};

struct Topology {
    // Linux's dom_shifts: the APIC ID's bits below the level above; a level the CPU does not list has the one
    // below's, so it holds no bits of its own.
    uint8_t shifts[TOPOLOGY_LEVELS];
    // The leaf the shifts came from (0x1f, 0xb, 0x80000026, 0x80000008), or 1 for CPUID 1 and 4's counts.
    uint32_t leaf;
};

typedef struct CpuidResult TopologyCpuid(void *context, uint32_t leaf, uint32_t subleaf);

// The shifts from CPUID, by vendor as Linux's parse_topology: Intel's 0x1f, else 0xb, else CPUID 1 and 4's counts;
// AMD's and Hygon's 0x1f, 0x80000026, 0xb, else 0x80000008, then 0x8000001e's threads. Linux's FW_BUG lines for a
// leaf that contradicts itself, on log.
struct Topology topologyRead(TopologyCpuid *cpuid, void *context, struct Log *log);

// The level's unit holding apicId, numbered as Linux's (the APIC ID above the level's bits): its package, die, core.
static inline uint32_t topologyUnit(const struct Topology *topology, enum TopologyLevel level, uint32_t apicId) {
    return level == TOPOLOGY_THREAD ? apicId : apicId >> topology->shifts[level - 1];
}

// Linux's topology_is_primary_thread: the APIC ID's thread bits are 0. Primary threads are woken before their
// siblings, as Linux's parallel bring-up, so no sibling runs while its core's first thread loads microcode.
static inline bool topologyIsPrimaryThread(const struct Topology *topology, uint32_t apicId) {
    return (apicId & ((1u << topology->shifts[TOPOLOGY_THREAD]) - 1)) == 0;
}

// A core's own shifts against the boot core's: Linux's FW_BUG line for each level that differs; how many did.
unsigned topologyCompare(struct Log *log, unsigned core, const struct Topology *own, const struct Topology *boot);

// Linux's CPU topo lines for the cores' APIC IDs (count of them, sorted in place): packages, dies, threads a core, and
// the first package's cores and threads.
void topologyLog(struct Log *log, const struct Topology *topology, uint32_t apicIds[], size_t count);
