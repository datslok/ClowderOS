#include "log/log.h"
#include "log_helpers.h"
#include "smp/topology.h"
#include "test.h"

#include <string.h>

static struct Collected collected;
static struct LogConsole console;

static struct Log *startLog(void) {
    logRemoveConsole(&kernelLog, &console);
    collected = (struct Collected){0};
    collectFromNow(&kernelLog, &console, &collected);
    return &kernelLog;
}

static bool logged(const char *line) {
    return strstr(collected.text, line) != nullptr;
}

// A simulated CPU: the leaves it answers, zeros for any other.
struct Leaf {
    uint32_t leaf;
    uint32_t subleaf;
    struct CpuidResult result;
};

struct FakeCpu {
    const struct Leaf *leaves;
    size_t count;
};

static struct CpuidResult fakeCpuid(void *context, uint32_t leaf, uint32_t subleaf) {
    const struct FakeCpu *cpu = context;
    for (size_t index = 0; index < cpu->count; index++) {
        if (cpu->leaves[index].leaf == leaf && cpu->leaves[index].subleaf == subleaf) {
            return cpu->leaves[index].result;
        }
    }
    return (struct CpuidResult){};
}

#define READ(leaves) topologyRead(fakeCpuid, &(struct FakeCpu){(leaves), sizeof(leaves) / sizeof((leaves)[0])}, log)

// CPUID 0: the highest basic leaf, then the vendor string in EBX, EDX, ECX.
static constexpr struct CpuidResult INTEL_TO_0x1F = {
    .eax = 0x1f, .ebx = 0x756e6547, .edx = 0x49656e69, .ecx = 0x6c65746e};
static constexpr struct CpuidResult INTEL_TO_0x16 = {
    .eax = 0x16, .ebx = 0x756e6547, .edx = 0x49656e69, .ecx = 0x6c65746e};
static constexpr struct CpuidResult INTEL_TO_0x4 = {
    .eax = 0x4, .ebx = 0x756e6547, .edx = 0x49656e69, .ecx = 0x6c65746e};
static constexpr struct CpuidResult AMD_TO_0x10 = {
    .eax = 0x10, .ebx = 0x68747541, .edx = 0x69746e65, .ecx = 0x444d4163};

// An extended-topology subleaf: the shift to the next level (EAX), its logical CPUs (EBX), its type and number (ECX),
// the core's x2APIC ID (EDX).
static struct CpuidResult level(uint32_t shift, uint32_t cpus, uint32_t type, uint32_t subleaf, uint32_t id) {
    return (struct CpuidResult){.eax = shift, .ebx = cpus, .ecx = type << 8 | subleaf, .edx = id};
}

// Intel's 0x1f, two threads a core and 16 cores: the core's bits are 1-5, the package's from 6, so each level above
// the core owns none.
TEST(intelsLeaf0x1fGivesEachLevelsShift) {
    struct Log *log = startLog();
    const struct Leaf leaves[] = {
        {0, 0, INTEL_TO_0x1F},
        {0x1f, 0, level(1, 2, 1, 0, 0x45)},
        {0x1f, 1, level(6, 32, 2, 1, 0x45)},
    };
    struct Topology topology = READ(leaves);
    CHECK_EQUAL(topology.leaf, 0x1fu);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_THREAD], 1);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_CORE], 6);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_DIE], 6);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_PACKAGE], 6);
    CHECK_EQUAL(topologyUnit(&topology, TOPOLOGY_PACKAGE, 0x45), 1u);
    CHECK_EQUAL(topologyUnit(&topology, TOPOLOGY_CORE, 0x45), 0x22u);
    CHECK_EQUAL(topologyUnit(&topology, TOPOLOGY_THREAD, 0x45), 0x45u);
    CHECK(!logged("FW_BUG") && !logged("Firmware Bug"));
}

// A core's first thread has its thread bits 0: with two threads a core, the even APIC IDs.
TEST(primaryThreadsHaveNoThreadBits) {
    struct Log *log = startLog();
    const struct Leaf leaves[] = {
        {0, 0, INTEL_TO_0x1F},
        {0x1f, 0, level(1, 2, 1, 0, 0)},
        {0x1f, 1, level(6, 32, 2, 1, 0)},
    };
    struct Topology twoThreads = READ(leaves);
    CHECK(topologyIsPrimaryThread(&twoThreads, 0x44));
    CHECK(!topologyIsPrimaryThread(&twoThreads, 0x45));
    const struct Leaf oneThread[] = {
        {0, 0, INTEL_TO_0x1F},
        {0x1f, 0, level(0, 1, 1, 0, 0)},
        {0x1f, 1, level(4, 16, 2, 1, 0)},
    };
    struct Topology single = READ(oneThread);
    CHECK(topologyIsPrimaryThread(&single, 0x45));
    CHECK(!logged("FW_BUG") && !logged("Firmware Bug"));
}

// A die level in 0x1f takes bits of its own: packages of two dies.
TEST(aDieLevelOwnsItsBits) {
    struct Log *log = startLog();
    const struct Leaf leaves[] = {
        {0, 0, INTEL_TO_0x1F},
        {0x1f, 0, level(1, 2, 1, 0, 0)},
        {0x1f, 1, level(4, 16, 2, 1, 0)},
        {0x1f, 2, level(5, 32, 5, 2, 0)},
    };
    struct Topology topology = READ(leaves);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_TILE], 4);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_DIE], 5);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_PACKAGE], 5);
    CHECK_EQUAL(topologyUnit(&topology, TOPOLOGY_DIE, 0x31), 3u);
    CHECK_EQUAL(topologyUnit(&topology, TOPOLOGY_PACKAGE, 0x31), 1u);
}

// Without 0x1f (Kaby Lake's highest leaf is 0x16), Intel's 0xb.
TEST(intelFallsBackToLeaf0xb) {
    struct Log *log = startLog();
    const struct Leaf leaves[] = {
        {0, 0, INTEL_TO_0x16},
        {0x0b, 0, level(1, 2, 1, 0, 0)},
        {0x0b, 1, level(4, 4, 2, 1, 0)},
    };
    struct Topology topology = READ(leaves);
    CHECK_EQUAL(topology.leaf, 0x0bu);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_THREAD], 1);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_CORE], 4);
}

// Leaf 0xb names only threads and cores: a type past them is unknown, logged, and taken as the next level up.
TEST(leaf0xbsUnknownTypeIsTheNextLevel) {
    struct Log *log = startLog();
    const struct Leaf leaves[] = {
        {0, 0, INTEL_TO_0x16},
        {0x0b, 0, level(1, 2, 1, 0, 0)},
        {0x0b, 1, level(3, 8, 2, 1, 0)},
        {0x0b, 2, level(5, 32, 5, 2, 0)},
    };
    struct Topology topology = READ(leaves);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_CORE], 3);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_MODULE], 5);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_PACKAGE], 5);
    CHECK(logged("Topology: leaf 0xb:2 Unknown domain type 5\n"));
}

// Without either leaf, CPUID 1's logical count (HTT set) and CPUID 4's cores: 5 cores take 3 bits, 16 logical 4, so
// a thread bit below them.
TEST(intelWithoutTheLeavesCountsFromCpuid1And4) {
    struct Log *log = startLog();
    const struct Leaf leaves[] = {
        {0, 0, INTEL_TO_0x4},
        {1, 0, {.ebx = 16 << 16, .edx = 1u << 28}},
        {4, 0, {.eax = 4u << 26 | 1}},
    };
    struct Topology topology = READ(leaves);
    CHECK_EQUAL(topology.leaf, 1u);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_THREAD], 1);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_CORE], 4);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_PACKAGE], 4);
}

// Without HTT, CPUID 1's count means nothing: one thread a core.
TEST(withoutHttEachCoreIsOneThread) {
    struct Log *log = startLog();
    const struct Leaf leaves[] = {
        {0, 0, INTEL_TO_0x4},
        {1, 0, {.ebx = 16 << 16}},
        {4, 0, {.eax = 4u << 26 | 1}},
    };
    struct Topology topology = READ(leaves);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_THREAD], 0);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_CORE], 3);
}

// Another vendor (Centaur's "CentaurHauls") is read from the counts even with leaf 0xb, as Linux's.
TEST(anotherVendorCountsEvenWithLeaf0xb) {
    struct Log *log = startLog();
    const struct Leaf leaves[] = {
        {0, 0, {.eax = 0xb, .ebx = 0x746e6543, .edx = 0x48727561, .ecx = 0x736c7561}},
        {1, 0, {.ebx = 2 << 16, .edx = 1u << 28}},
        {4, 0, {.eax = 1u << 26 | 1}},
        {0x0b, 0, level(1, 2, 1, 0, 0)},
        {0x0b, 1, level(5, 32, 2, 1, 0)},
    };
    struct Topology topology = READ(leaves);
    CHECK_EQUAL(topology.leaf, 1u);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_CORE], 1);
}

// AMD's 0x80000026: its CCD is Linux's tile, its socket the die.
TEST(amdsLeaf0x80000026MapsCcdAndSocket) {
    struct Log *log = startLog();
    const struct Leaf leaves[] = {
        {0, 0, AMD_TO_0x10},
        {0x80000000, 0, {.eax = 0x80000026}},
        {0x80000026, 0, level(1, 2, 1, 0, 0)},
        {0x80000026, 1, level(3, 8, 2, 1, 0)},
        {0x80000026, 2, level(4, 16, 3, 2, 0)},
        {0x80000026, 3, level(5, 16, 4, 3, 0)},
    };
    struct Topology topology = READ(leaves);
    CHECK_EQUAL(topology.leaf, 0x80000026u);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_CORE], 3);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_MODULE], 3);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_TILE], 4);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_DIE], 5);
}

// AMD's 0x1f comes first when present, as Linux's.
TEST(amdTakes0x1fFirst) {
    struct Log *log = startLog();
    const struct Leaf leaves[] = {
        {0, 0, {.eax = 0x1f, .ebx = 0x68747541, .edx = 0x69746e65, .ecx = 0x444d4163}},
        {0x80000000, 0, {.eax = 0x80000026}},
        {0x1f, 0, level(1, 2, 1, 0, 0)},
        {0x1f, 1, level(5, 32, 2, 1, 0)},
        {0x80000026, 0, level(1, 2, 1, 0, 0)},
        {0x80000026, 1, level(3, 8, 2, 1, 0)},
    };
    struct Topology topology = READ(leaves);
    CHECK_EQUAL(topology.leaf, 0x1fu);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_CORE], 5);
}

// AMD without the extended leaves: 0x80000008's APIC ID core bits, then 0x8000001e's two threads a core on family
// 0x17 and later (TOPOEXT set).
TEST(amdWithoutTheLeavesReads0x80000008And0x8000001e) {
    struct Log *log = startLog();
    const struct Leaf leaves[] = {
        {0, 0, {.eax = 0xd, .ebx = 0x68747541, .edx = 0x69746e65, .ecx = 0x444d4163}},
        {1, 0, {.eax = 0x00a20f10}},
        {0x80000000, 0, {.eax = 0x8000001e}},
        {0x80000001, 0, {.ecx = 1u << 22}},
        {0x80000008, 0, {.ecx = 4u << 12 | 15}},
        {0x8000001e, 0, {.ebx = 1u << 8}},
    };
    struct Topology topology = READ(leaves);
    CHECK_EQUAL(topology.leaf, 0x80000008u);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_THREAD], 1);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_CORE], 4);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_PACKAGE], 4);
}

// 0x80000008 without the core bits: the threads' count (ECX's 4, plus 1) rounded up to a power of two.
TEST(amdsCoreBitsFromTheThreadCount) {
    struct Log *log = startLog();
    const struct Leaf leaves[] = {
        {0, 0, {.eax = 0xd, .ebx = 0x68747541, .edx = 0x69746e65, .ecx = 0x444d4163}},
        {0x80000000, 0, {.eax = 0x80000008}},
        {0x80000008, 0, {.ecx = 4}},
    };
    struct Topology topology = READ(leaves);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_THREAD], 0);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_CORE], 3);
}

// A thread level of shift 0 but two CPUs is fixed to 1, as Linux's, with its line.
TEST(aThreadLevelOfShift0WithCpusIsFixed) {
    struct Log *log = startLog();
    const struct Leaf leaves[] = {
        {0, 0, INTEL_TO_0x1F},
        {0x1f, 0, level(0, 2, 1, 0, 0)},
        {0x1f, 1, level(4, 16, 2, 1, 0)},
    };
    struct Topology topology = READ(leaves);
    CHECK_EQUAL(topology.shifts[TOPOLOGY_THREAD], 1);
    CHECK(logged("CPUID leaf 0x1f subleaf 0 has shift level 0 but 2 CPUs. Fixing it up.\n"));
}

// Every subleaf names the same x2APIC ID; one that does not is a firmware bug.
TEST(aSubleafWithAnotherApicIdIsAFirmwareBug) {
    struct Log *log = startLog();
    const struct Leaf leaves[] = {
        {0, 0, INTEL_TO_0x1F},
        {0x1f, 0, level(1, 2, 1, 0, 2)},
        {0x1f, 1, level(4, 16, 2, 1, 3)},
    };
    READ(leaves);
    CHECK(logged("[Firmware Bug]: CPUID leaf 0x1f subleaf 1 APIC ID mismatch 3 != 2\n"));
}

// A core whose shifts differ from the boot core's: a line for each level, Linux's numbers for them.
TEST(anotherCoresShiftsAreComparedLevelByLevel) {
    struct Log *log = startLog();
    struct Topology boot = {.shifts = {1, 6, 6, 6, 6, 6, 6}};
    struct Topology same = boot;
    CHECK_EQUAL(topologyCompare(log, 2, &same, &boot), 0u);
    struct Topology other = {.shifts = {1, 4, 4, 4, 4, 4, 4}};
    CHECK_EQUAL(topologyCompare(log, 3, &other, &boot), 6u);
    CHECK(logged("[Firmware Bug]: CPU3: Topology domain 1 shift 4 != 6\n"));
    CHECK(logged("[Firmware Bug]: CPU3: Topology domain 6 shift 4 != 6\n"));
    CHECK(!logged("domain 0"));
}

// Two packages of 4 cores, 2 threads each (APIC IDs 0-7 and 16-23): Linux's lines and widths.
TEST(theTopologyIsLoggedAsLinux) {
    struct Log *log = startLog();
    struct Topology topology = {.shifts = {1, 4, 4, 4, 4, 4, 4}};
    uint32_t ids[] = {17, 0, 1, 2, 3, 4, 5, 6, 7, 16, 18, 19, 20, 21, 22, 23};
    topologyLog(log, &topology, ids, sizeof(ids) / sizeof(ids[0]));
    CHECK(logged("] CPU topo: Max. logical packages:   2\n"));
    CHECK(logged("] CPU topo: Max. logical dies:       2\n"));
    CHECK(logged("] CPU topo: Max. dies per package:   1\n"));
    CHECK(logged("] CPU topo: Max. threads per core:   2\n"));
    CHECK(logged("] CPU topo: Num. cores per package:     4\n"));
    CHECK(logged("] CPU topo: Num. threads per package:   8\n"));
}

// One core: one of everything.
TEST(oneCoreIsOneOfEach) {
    struct Log *log = startLog();
    struct Topology topology = {};
    uint32_t ids[] = {0};
    topologyLog(log, &topology, ids, 1);
    CHECK(logged("Max. logical packages:   1\n"));
    CHECK(logged("Max. threads per core:   1\n"));
    CHECK(logged("Num. cores per package:     1\n"));
}

// The cache ID, Linux's llc_id, on simulated CPUs. CPUID 4's and 0x8000001D's EAX: the cache's type (1 data, 2
// instructions, 3 unified) and level, and the threads sharing it less one in bits 14-25.
static constexpr struct CpuidResult INTEL_TO_0x3 = {
    .eax = 0x3, .ebx = 0x756e6547, .edx = 0x49656e69, .ecx = 0x6c65746e};
static constexpr struct CpuidResult HYGON_TO_0xD = {
    .eax = 0xd, .ebx = 0x6f677948, .edx = 0x6e65476e, .ecx = 0x656e6975};

static struct CpuidResult cache(uint32_t type, uint32_t level, uint32_t sharing) {
    return (struct CpuidResult){.eax = type | level << 5 | (sharing - 1) << 14};
}

// CPUID 1's EAX for a family and model, the extended fields as both vendors encode them.
static struct CpuidResult signature(unsigned family, unsigned model) {
    uint32_t base = family >= 0xf ? 0xf : family;
    uint32_t extended = family >= 0xf ? family - 0xf : 0;
    return (struct CpuidResult){.eax = extended << 20 | (model >> 4) << 16 | base << 8 | (model & 0xf) << 4};
}

// AMD's extended leaves: the highest, TOPOEXT (0x80000001 ECX bit 22), an L3 (0x80000006 EDX non-zero).
static constexpr struct CpuidResult AMD_EXTENDED_TO_0x8000001E = {.eax = 0x8000001e};
static constexpr struct CpuidResult AMD_TOPOEXT = {.ecx = 1u << 22};
static constexpr struct CpuidResult AMD_HAS_L3 = {.edx = 0x02002140};

#define CACHE_ID(leaves, topology, apicId)                                                                             \
    topologyCacheId(fakeCpuid, &(struct FakeCpu){(leaves), sizeof(leaves) / sizeof((leaves)[0])}, (topology), (apicId))

// Intel's leaf 4: the L3, shared by 16 threads, names the APIC ID with its 4 low bits cleared, as Linux's
// calc_cache_topo_id; the L2 shared by 2 is not the last level.
TEST(intelsLastLevelCacheIsItsL3ByLeaf4) {
    const struct Leaf leaves[] = {
        {0, 0, INTEL_TO_0x1F},  {4, 0, cache(1, 1, 2)},  {4, 1, cache(2, 1, 2)},
        {4, 2, cache(3, 2, 2)}, {4, 3, cache(3, 3, 16)},
    };
    struct Topology topology = {.shifts = {1, 6, 6, 6, 6, 6, 6}};
    CHECK_EQUAL(CACHE_ID(leaves, &topology, 0x13), 0x10u);
    CHECK_EQUAL(CACHE_ID(leaves, &topology, 0x2f), 0x20u);
    CHECK_EQUAL(CACHE_ID(leaves, &topology, 0x0f), 0x00u);
}

// Without an L3 the L2 is the last level: a core's 2 threads share it (an old Atom), so the count's order is 1, where
// a count off by one would give 0.
TEST(intelsLastLevelCacheIsItsL2WithoutAnL3) {
    const struct Leaf leaves[] = {
        {0, 0, INTEL_TO_0x1F},
        {4, 0, cache(1, 1, 2)},
        {4, 1, cache(2, 1, 2)},
        {4, 2, cache(3, 2, 2)},
    };
    struct Topology topology = {.shifts = {1, 4, 4, 4, 4, 4, 4}};
    CHECK_EQUAL(CACHE_ID(leaves, &topology, 0x7), 0x6u);
}

// Before leaf 4 (Linux's intel_cacheinfo_done): only threads could share, so the package is the cache, not the core.
TEST(intelWithoutLeaf4SharesItsPackage) {
    const struct Leaf leaves[] = {{0, 0, INTEL_TO_0x3}};
    struct Topology topology = {.shifts = {1, 2, 2, 2, 2, 2, 2}};
    CHECK_EQUAL(CACHE_ID(leaves, &topology, 0x5), 0x1u);
}

// AMD from Zen 2 (family 0x19 here): 0x8000001D's last leaf, the L3, shared by 16 threads, so the APIC ID shifted
// by 4, as Linux's get_cache_id.
TEST(amdsLastLevelCacheIsItsL3By0x8000001D) {
    const struct Leaf leaves[] = {
        {0, 0, AMD_TO_0x10},
        {1, 0, signature(0x19, 0x61)},
        {0x80000000, 0, AMD_EXTENDED_TO_0x8000001E},
        {0x80000001, 0, AMD_TOPOEXT},
        {0x80000006, 0, AMD_HAS_L3},
        {0x8000001d, 0, cache(1, 1, 2)},
        {0x8000001d, 1, cache(2, 1, 2)},
        {0x8000001d, 2, cache(3, 2, 2)},
        {0x8000001d, 3, cache(3, 3, 16)},
    };
    struct Topology topology = {.shifts = {1, 4, 4, 4, 4, 4, 4}};
    CHECK_EQUAL(CACHE_ID(leaves, &topology, 0x1b), 0x1u);
    CHECK_EQUAL(CACHE_ID(leaves, &topology, 0x0b), 0x0u);
}

// Zen 1 (family 0x17, models to 0x1f): the core complex, APIC ID bit 3 up, whatever 0x8000001D says.
TEST(zen1sLastLevelCacheIsItsCoreComplex) {
    const struct Leaf leaves[] = {
        {0, 0, AMD_TO_0x10},          {1, 0, signature(0x17, 0x08)}, {0x80000000, 0, AMD_EXTENDED_TO_0x8000001E},
        {0x80000001, 0, AMD_TOPOEXT}, {0x80000006, 0, AMD_HAS_L3},   {0x8000001d, 0, cache(3, 3, 16)},
    };
    struct Topology topology = {.shifts = {1, 4, 4, 4, 4, 4, 4}};
    CHECK_EQUAL(CACHE_ID(leaves, &topology, 0x0b), 0x1u);
    CHECK_EQUAL(CACHE_ID(leaves, &topology, 0x13), 0x2u);
}

// Before Zen (family 0x15): the node, 0x8000001E ECX's low byte.
TEST(preZensLastLevelCacheIsItsNode) {
    const struct Leaf leaves[] = {
        {0, 0, AMD_TO_0x10},          {1, 0, signature(0x15, 0x02)}, {0x80000000, 0, AMD_EXTENDED_TO_0x8000001E},
        {0x80000001, 0, AMD_TOPOEXT}, {0x80000006, 0, AMD_HAS_L3},   {0x8000001e, 0, {.ecx = 0x103}},
    };
    struct Topology topology = {.shifts = {0, 3, 3, 3, 3, 3, 3}};
    CHECK_EQUAL(CACHE_ID(leaves, &topology, 0x2), 0x3u);
}

// Without TOPOEXT, or without an L3, Linux's legacy_set_llc: the APIC ID above the core level, the die.
TEST(amdWithoutTopoextOrL3SharesItsDie) {
    const struct Leaf noTopoext[] = {
        {0, 0, AMD_TO_0x10},         {1, 0, signature(0x19, 0x61)},   {0x80000000, 0, AMD_EXTENDED_TO_0x8000001E},
        {0x80000006, 0, AMD_HAS_L3}, {0x8000001d, 0, cache(3, 3, 2)},
    };
    const struct Leaf noL3[] = {
        {0, 0, AMD_TO_0x10},          {1, 0, signature(0x19, 0x61)},   {0x80000000, 0, AMD_EXTENDED_TO_0x8000001E},
        {0x80000001, 0, AMD_TOPOEXT}, {0x8000001d, 0, cache(3, 3, 2)},
    };
    struct Topology topology = {.shifts = {1, 3, 3, 3, 3, 3, 3}};
    CHECK_EQUAL(CACHE_ID(noTopoext, &topology, 0x0d), 0x1u);
    CHECK_EQUAL(CACHE_ID(noL3, &topology, 0x0d), 0x1u);
}

// Hygon (with TOPOEXT and an L3): the core complex, as Zen 1.
TEST(hygonsLastLevelCacheIsItsCoreComplex) {
    const struct Leaf leaves[] = {
        {0, 0, HYGON_TO_0xD},         {1, 0, signature(0x18, 0x01)}, {0x80000000, 0, AMD_EXTENDED_TO_0x8000001E},
        {0x80000001, 0, AMD_TOPOEXT}, {0x80000006, 0, AMD_HAS_L3},
    };
    struct Topology topology = {.shifts = {1, 4, 4, 4, 4, 4, 4}};
    CHECK_EQUAL(CACHE_ID(leaves, &topology, 0x1a), 0x3u);
}
