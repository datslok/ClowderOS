#include "smp/topology.h"

#include "lib/sort.h"

// Linux's FW_BUG prefix (include/linux/printk.h).
#define FW_BUG "[Firmware Bug]: "

struct Reader {
    TopologyCpuid *cpuid;
    void *context;
    struct Log *log;
    uint32_t highestLeaf;
    uint32_t highestExtended;
};

static struct CpuidResult readLeaf(const struct Reader *reader, uint32_t leaf, uint32_t subleaf) {
    return reader->cpuid(reader->context, leaf, subleaf);
}

// Linux's get_count_order: the bits to number count things, 0 for one.
static uint8_t countOrder(uint32_t count) {
    uint8_t order = 0;
    while (order < 32 && (1ull << order) < count) {
        order++;
    }
    return order;
}

// Linux's topology_set_dom: level's shift, and every level above it as wide until a later one says otherwise.
static void setLevel(struct Topology *topology, enum TopologyLevel level, uint8_t shift) {
    for (unsigned above = level; above < TOPOLOGY_LEVELS; above++) {
        topology->shifts[above] = shift;
    }
}

// Each leaf's level types (from 1; type 0 ends the list) as Linux's domains.
static const enum TopologyLevel LEAF_1F_TYPES[] = {[1] = TOPOLOGY_THREAD, TOPOLOGY_CORE, TOPOLOGY_MODULE,
                                                   TOPOLOGY_TILE,         TOPOLOGY_DIE,  TOPOLOGY_DIE_GROUP};
static const enum TopologyLevel LEAF_0B_TYPES[] = {[1] = TOPOLOGY_THREAD, TOPOLOGY_CORE};
// AMD's CCD as Linux's tile, its socket as the die.
static const enum TopologyLevel LEAF_80000026_TYPES[] = {
    [1] = TOPOLOGY_THREAD, TOPOLOGY_CORE, TOPOLOGY_TILE, TOPOLOGY_DIE};

struct LeafTypes {
    const enum TopologyLevel *levels;
    unsigned count;
};

// Linux's parse_topology_leaf: subleaves until one of type 0 or no CPUs; false when the first already is.
static bool readExtendedLeaf(const struct Reader *reader, uint32_t leaf, struct LeafTypes types,
                             struct Topology *topology) {
    enum TopologyLevel last = TOPOLOGY_THREAD;
    uint32_t firstId = 0;
    unsigned subleaf = 0;
    for (; subleaf < TOPOLOGY_LEVELS; subleaf++) {
        struct CpuidResult result = readLeaf(reader, leaf, subleaf);
        unsigned type = result.ecx >> 8 & 0xff;
        unsigned cpus = result.ebx & 0xffff;
        uint8_t shift = result.eax & 0x1f;
        if (type == 0 || cpus == 0) {
            break;
        }
        enum TopologyLevel level;
        if (type < types.count) {
            level = types.levels[type];
        } else {
            logWriteTo(reader->log, LOG_ERR, "Topology: leaf 0x%x:%u Unknown domain type %u", leaf, subleaf, type);
            level = (enum TopologyLevel)(last + 1);
        }
        if (subleaf == 0) {
            firstId = result.edx;
            if (shift == 0 && cpus > 1) {
                logWriteTo(reader->log, LOG_WARNING,
                           "CPUID leaf 0x%x subleaf 0 has shift level 0 but %u CPUs. Fixing it up.", leaf, cpus);
                shift = countOrder(cpus);
            }
        } else if (result.edx != firstId) {
            logWriteTo(reader->log, LOG_WARNING, FW_BUG "CPUID leaf 0x%x subleaf %u APIC ID mismatch %x != %x", leaf,
                       subleaf, result.edx, firstId);
        }
        if (level < TOPOLOGY_PACKAGE) {
            setLevel(topology, level, shift);
            last = level;
        }
    }
    if (subleaf == 0) {
        return false;
    }
    topology->leaf = leaf;
    return true;
}

// Linux's cpu_parse_topology_ext: 0x1f, then AMD's 0x80000026, then 0xb.
static bool readExtended(const struct Reader *reader, bool amd, struct Topology *topology) {
    const struct LeafTypes leaf1f = {LEAF_1F_TYPES, sizeof(LEAF_1F_TYPES) / sizeof(LEAF_1F_TYPES[0])};
    const struct LeafTypes leaf26 = {LEAF_80000026_TYPES, sizeof(LEAF_80000026_TYPES) / sizeof(LEAF_80000026_TYPES[0])};
    const struct LeafTypes leaf0b = {LEAF_0B_TYPES, sizeof(LEAF_0B_TYPES) / sizeof(LEAF_0B_TYPES[0])};
    if (reader->highestLeaf >= 0x1f && readExtendedLeaf(reader, 0x1f, leaf1f, topology)) {
        return true;
    }
    if (amd && reader->highestExtended >= 0x80000026 && readExtendedLeaf(reader, 0x80000026, leaf26, topology)) {
        return true;
    }
    return reader->highestLeaf >= 0x0b && readExtendedLeaf(reader, 0x0b, leaf0b, topology);
}

// Linux's parse_legacy: CPUID 4's cores (EAX bits 26-31, plus 1, when the leaf has a cache), and with HTT CPUID 1's
// logical count over them as threads.
static void readLegacy(const struct Reader *reader, struct Topology *topology) {
    uint32_t cores = 1;
    if (reader->highestLeaf >= 4) {
        uint32_t cache = readLeaf(reader, 4, 0).eax;
        if ((cache & 0x1f) != 0) {
            cores = (cache >> 26) + 1;
        }
    }
    uint8_t coreShift = countOrder(cores);
    uint8_t threadShift = 0;
    struct CpuidResult leaf1 = readLeaf(reader, 1, 0);
    if ((leaf1.edx & 1u << 28) != 0) {
        uint8_t logicalShift = countOrder(leaf1.ebx >> 16 & 0xff);
        threadShift = logicalShift > coreShift ? logicalShift - coreShift : 0;
        coreShift += threadShift;
    }
    setLevel(topology, TOPOLOGY_THREAD, threadShift);
    setLevel(topology, TOPOLOGY_CORE, coreShift);
    topology->leaf = 1;
}

// Linux's parse_8000_0008: ECX's APIC ID core bits (12-15), else its threads (bits 0-7, plus 1) rounded up.
static bool readAmdCount(const struct Reader *reader, struct Topology *topology) {
    if (reader->highestExtended < 0x80000008) {
        return false;
    }
    uint32_t ecx = readLeaf(reader, 0x80000008, 0).ecx;
    uint8_t shift = ecx >> 12 & 0xf;
    if (shift == 0) {
        shift = countOrder((ecx & 0xff) + 1);
    }
    setLevel(topology, TOPOLOGY_THREAD, 0);
    setLevel(topology, TOPOLOGY_CORE, shift);
    topology->leaf = 0x80000008;
    return true;
}

// Linux's parse_8000_001e, its part on the shifts: with TOPOEXT (0x80000001 ECX bit 22) and no extended leaf, family
// 0x17 and later name their threads a core (EBX bits 8-15, plus 1): the thread level alone, as topology_update_dom.
static void readAmdThreads(const struct Reader *reader, bool extended, struct Topology *topology) {
    if (extended || reader->highestExtended < 0x8000001e || (readLeaf(reader, 0x80000001, 0).ecx & 1u << 22) == 0) {
        return;
    }
    if (cpuFamilyOf(readLeaf(reader, 1, 0).eax) >= 0x17) {
        topology->shifts[TOPOLOGY_THREAD] = countOrder((readLeaf(reader, 0x8000001e, 0).ebx >> 8 & 0xff) + 1);
    }
}

struct Topology topologyRead(TopologyCpuid *cpuid, void *context, struct Log *log) {
    struct CpuidResult leaf0 = cpuid(context, 0, 0);
    struct Reader reader = {
        .cpuid = cpuid,
        .context = context,
        .log = log,
        .highestLeaf = leaf0.eax,
        .highestExtended = cpuid(context, 0x80000000, 0).eax,
    };
    struct Topology topology = {};
    enum CpuVendor vendor = cpuVendorOf(leaf0);
    if (vendor == CPU_VENDOR_AMD || vendor == CPU_VENDOR_HYGON) {
        bool extended = readExtended(&reader, true, &topology);
        if (extended || readAmdCount(&reader, &topology)) {
            readAmdThreads(&reader, extended, &topology);
        }
    } else if (vendor != CPU_VENDOR_INTEL || !readExtended(&reader, false, &topology)) {
        // Linux's Centaur and Zhaoxin use the counts too; a vendor it does not know is read the same way here.
        readLegacy(&reader, &topology);
    }
    return topology;
}

// CPUID 4's and 0x8000001D's EAX: the cache's type (0 ends the list) and level, the threads sharing it less one.
static unsigned cacheType(uint32_t eax) {
    return eax & 0x1f;
}

static unsigned cacheLevel(uint32_t eax) {
    return eax >> 5 & 0x7;
}

// Linux's get_count_order of the sharing threads: the APIC ID's bits that differ within the cache.
static uint8_t cacheSharingShift(uint32_t eax) {
    return countOrder((eax >> 14 & 0xfff) + 1);
}

// More subleaves than any CPU lists, so a CPUID that never ends its list cannot hang the boot.
static constexpr unsigned CACHE_LEAVES_MOST = 64;

// Linux's intel_cacheinfo_0x4 and intel_cacheinfo_done: the L3's ID, else the L2's, as calc_cache_topo_id; else
// (no leaf 4, or neither level listed) the package's.
static uint32_t intelCacheId(const struct Reader *reader, const struct Topology *topology, uint32_t apicId) {
    uint32_t l2 = UINT32_MAX;
    uint32_t l3 = UINT32_MAX;
    for (unsigned subleaf = 0; reader->highestLeaf >= 4 && subleaf < CACHE_LEAVES_MOST; subleaf++) {
        uint32_t eax = readLeaf(reader, 4, subleaf).eax;
        if (cacheType(eax) == 0) {
            break;
        }
        uint32_t id = apicId & ~((1u << cacheSharingShift(eax)) - 1);
        if (cacheLevel(eax) == 2) {
            l2 = id;
        } else if (cacheLevel(eax) == 3) {
            l3 = id;
        }
    }
    if (l3 != UINT32_MAX) {
        return l3;
    }
    return l2 != UINT32_MAX ? l2 : topologyUnit(topology, TOPOLOGY_PACKAGE, apicId);
}

// Linux's cacheinfo_amd_init_llc_id from Zen 2: the APIC ID above the last 0x8000001D leaf's sharing threads, as
// get_cache_id; false when the leaf lists none.
static bool amdLeafCacheId(const struct Reader *reader, uint32_t apicId, uint32_t *id) {
    uint32_t last = 0;
    unsigned count = 0;
    for (; count < CACHE_LEAVES_MOST; count++) {
        uint32_t eax = readLeaf(reader, 0x8000001d, count).eax;
        if (cacheType(eax) == 0) {
            break;
        }
        last = eax;
    }
    if (count == 0) {
        return false;
    }
    *id = apicId >> cacheSharingShift(last);
    return true;
}

// Linux's parse_8000_001e's part on the cache, for AMD and Hygon: only with TOPOEXT and an L3 (0x80000006 EDX);
// false leaves it to legacy_set_llc.
static bool amdCacheId(const struct Reader *reader, enum CpuVendor vendor, uint32_t apicId, uint32_t *id) {
    if (reader->highestExtended < 0x80000006 || (readLeaf(reader, 0x80000001, 0).ecx & 1u << 22) == 0 ||
        readLeaf(reader, 0x80000006, 0).edx == 0) {
        return false;
    }
    uint32_t signature = readLeaf(reader, 1, 0).eax;
    unsigned family = cpuFamilyOf(signature);
    if (vendor == CPU_VENDOR_HYGON || (family == 0x17 && cpuModelOf(signature) <= 0x1f)) {
        *id = apicId >> 3;
        return true;
    }
    if (family < 0x17) {
        *id = readLeaf(reader, 0x8000001e, 0).ecx & 0xff;
        return true;
    }
    return amdLeafCacheId(reader, apicId, id);
}

uint32_t topologyCacheId(TopologyCpuid *cpuid, void *context, const struct Topology *topology, uint32_t apicId) {
    struct CpuidResult leaf0 = cpuid(context, 0, 0);
    struct Reader reader = {
        .cpuid = cpuid,
        .context = context,
        .highestLeaf = leaf0.eax,
        .highestExtended = cpuid(context, 0x80000000, 0).eax,
    };
    enum CpuVendor vendor = cpuVendorOf(leaf0);
    if (vendor != CPU_VENDOR_AMD && vendor != CPU_VENDOR_HYGON) {
        return intelCacheId(&reader, topology, apicId);
    }
    uint32_t id;
    return amdCacheId(&reader, vendor, apicId, &id) ? id : apicId >> topology->shifts[TOPOLOGY_CORE];
}

unsigned topologyCompare(struct Log *log, unsigned core, const struct Topology *own, const struct Topology *boot) {
    unsigned differ = 0;
    for (unsigned level = 0; level < TOPOLOGY_LEVELS; level++) {
        if (own->shifts[level] != boot->shifts[level]) {
            logWriteTo(log, LOG_ERR, FW_BUG "CPU%u: Topology domain %u shift %u != %u", core, level, own->shifts[level],
                       boot->shifts[level]);
            differ++;
        }
    }
    return differ;
}

static int compareIds(const void *left, const void *right) {
    uint32_t a = *(const uint32_t *)left;
    uint32_t b = *(const uint32_t *)right;
    return (a > b) - (a < b);
}

// The level's units among the sorted IDs, or only those in package (all with package UINT32_MAX): sorted IDs give
// each unit's IDs together, so a unit is counted where its number changes.
static unsigned countUnits(const struct Topology *topology, enum TopologyLevel level, const uint32_t ids[],
                           size_t count, uint32_t package) {
    unsigned units = 0;
    bool any = false;
    uint32_t previous = 0;
    for (size_t index = 0; index < count; index++) {
        if (package != UINT32_MAX && topologyUnit(topology, TOPOLOGY_PACKAGE, ids[index]) != package) {
            continue;
        }
        uint32_t unit = topologyUnit(topology, level, ids[index]);
        if (!any || unit != previous) {
            units++;
        }
        any = true;
        previous = unit;
    }
    return units;
}

void topologyLog(struct Log *log, const struct Topology *topology, uint32_t apicIds[], size_t count) {
    if (count == 0) {
        return;
    }
    sort(apicIds, count, sizeof(apicIds[0]), compareIds);
    unsigned packages = countUnits(topology, TOPOLOGY_PACKAGE, apicIds, count, UINT32_MAX);
    unsigned dies = countUnits(topology, TOPOLOGY_DIE, apicIds, count, UINT32_MAX);
    unsigned cores = countUnits(topology, TOPOLOGY_CORE, apicIds, count, UINT32_MAX);
    unsigned threads = countUnits(topology, TOPOLOGY_THREAD, apicIds, count, UINT32_MAX);
    uint32_t first = topologyUnit(topology, TOPOLOGY_PACKAGE, apicIds[0]);
    // Linux's lines but its nodes': there is one node until NUMA.
    logWriteTo(log, LOG_INFO, "CPU topo: Max. logical packages: %3u", packages);
    logWriteTo(log, LOG_INFO, "CPU topo: Max. logical dies:     %3u", dies);
    logWriteTo(log, LOG_INFO, "CPU topo: Max. dies per package: %3u", 1u << (countOrder(dies) - countOrder(packages)));
    logWriteTo(log, LOG_INFO, "CPU topo: Max. threads per core: %3u", (threads + cores - 1) / cores);
    logWriteTo(log, LOG_INFO, "CPU topo: Num. cores per package:   %3u",
               countUnits(topology, TOPOLOGY_CORE, apicIds, count, first));
    logWriteTo(log, LOG_INFO, "CPU topo: Num. threads per package: %3u",
               countUnits(topology, TOPOLOGY_THREAD, apicIds, count, first));
}
