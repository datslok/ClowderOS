#include "arch/cpu_flaws.h"

#include <stddef.h>

// Linux's two lists, read on Dec 7, 2026's master (cpu_vuln_whitelist, cpu_vuln_blacklist): what a model is free of,
// where everything else is taken as flawed, and what it has, where everything else is taken as free. Left out: CPUs
// without 64-bit mode, and Zhaoxin's, which Linux frees of four flaws and we defend as unknown.
enum CpuFree : uint16_t {
    FREE_SPECULATION = 1u << 0,
    FREE_MELTDOWN = 1u << 1,
    FREE_STORE_BYPASS = 1u << 2,
    FREE_L1TF = 1u << 3,
    FREE_MDS = 1u << 4,
    ONLY_MSBDS = 1u << 5,
    FREE_SWAPGS = 1u << 6,
    FREE_BHI = 1u << 7,
};

enum CpuListed : uint16_t {
    HAS_SRBDS = 1u << 0,
    HAS_MMIO = 1u << 1,
    // MMIO Stale Data's variant treated as SRBDS.
    HAS_MMIO_SBDS = 1u << 2,
    HAS_RETBLEED = 1u << 3,
    HAS_SRSO = 1u << 4,
    HAS_GDS = 1u << 5,
    HAS_RFDS = 1u << 6,
    HAS_ITS = 1u << 7,
    HAS_TSA = 1u << 8,
};

// An Intel CPU of family 6, up to a stepping; the first row that matches counts.
struct IntelModel {
    uint8_t model;
    uint8_t lastStepping;
    uint16_t marks;
};

static constexpr uint8_t ANY_STEPPING = 0xf;
static constexpr unsigned INTEL_FAMILY = 6;

static constexpr uint16_t SILVERMONT = FREE_STORE_BYPASS | FREE_L1TF | ONLY_MSBDS | FREE_SWAPGS;
static constexpr uint16_t GOLDMONT = FREE_MDS | FREE_L1TF | FREE_SWAPGS;

static constexpr struct IntelModel INTEL_FREE[] = {
    // Bonnell and Saltwell, the Atoms running in order.
    {.model = 0x1c, .lastStepping = ANY_STEPPING, .marks = FREE_SPECULATION},
    {.model = 0x26, .lastStepping = ANY_STEPPING, .marks = FREE_SPECULATION},
    {.model = 0x27, .lastStepping = ANY_STEPPING, .marks = FREE_SPECULATION},
    {.model = 0x35, .lastStepping = ANY_STEPPING, .marks = FREE_SPECULATION},
    {.model = 0x36, .lastStepping = ANY_STEPPING, .marks = FREE_SPECULATION},
    // Silvermont, Airmont, Xeon Phi.
    {.model = 0x37, .lastStepping = ANY_STEPPING, .marks = SILVERMONT},
    {.model = 0x4a, .lastStepping = ANY_STEPPING, .marks = SILVERMONT},
    {.model = 0x4c, .lastStepping = ANY_STEPPING, .marks = SILVERMONT},
    {.model = 0x4d, .lastStepping = ANY_STEPPING, .marks = SILVERMONT},
    {.model = 0x57, .lastStepping = ANY_STEPPING, .marks = SILVERMONT},
    {.model = 0x5a, .lastStepping = ANY_STEPPING, .marks = SILVERMONT},
    {.model = 0x85, .lastStepping = ANY_STEPPING, .marks = SILVERMONT},
    // Airmont NP.
    {.model = 0x75, .lastStepping = ANY_STEPPING, .marks = FREE_STORE_BYPASS | FREE_L1TF | FREE_SWAPGS},
    // Goldmont, Denverton, Goldmont Plus.
    {.model = 0x5c, .lastStepping = ANY_STEPPING, .marks = GOLDMONT},
    {.model = 0x5f, .lastStepping = ANY_STEPPING, .marks = GOLDMONT},
    {.model = 0x7a, .lastStepping = ANY_STEPPING, .marks = GOLDMONT},
};

static constexpr uint16_t SKYLAKE = HAS_MMIO | HAS_RETBLEED | HAS_GDS | HAS_SRBDS;
static constexpr uint16_t COMET_LAKE = HAS_MMIO | HAS_MMIO_SBDS | HAS_RETBLEED | HAS_GDS | HAS_ITS;

static constexpr struct IntelModel INTEL_LISTED[] = {
    // Ivy Bridge, Haswell, Broadwell; then Haswell's and Broadwell's servers.
    {.model = 0x3a, .lastStepping = ANY_STEPPING, .marks = HAS_SRBDS},
    {.model = 0x3c, .lastStepping = ANY_STEPPING, .marks = HAS_SRBDS},
    {.model = 0x45, .lastStepping = ANY_STEPPING, .marks = HAS_SRBDS},
    {.model = 0x46, .lastStepping = ANY_STEPPING, .marks = HAS_SRBDS},
    {.model = 0x3d, .lastStepping = ANY_STEPPING, .marks = HAS_SRBDS},
    {.model = 0x47, .lastStepping = ANY_STEPPING, .marks = HAS_SRBDS},
    {.model = 0x3f, .lastStepping = ANY_STEPPING, .marks = HAS_MMIO},
    {.model = 0x4f, .lastStepping = ANY_STEPPING, .marks = HAS_MMIO},
    {.model = 0x56, .lastStepping = ANY_STEPPING, .marks = HAS_MMIO},
    // Skylake's servers, Skylake, Kaby Lake and what followed under its numbers.
    {.model = 0x55, .lastStepping = 0x5, .marks = HAS_MMIO | HAS_RETBLEED | HAS_GDS},
    {.model = 0x55, .lastStepping = ANY_STEPPING, .marks = HAS_MMIO | HAS_RETBLEED | HAS_GDS | HAS_ITS},
    {.model = 0x4e, .lastStepping = ANY_STEPPING, .marks = SKYLAKE},
    {.model = 0x5e, .lastStepping = ANY_STEPPING, .marks = SKYLAKE},
    {.model = 0x8e, .lastStepping = 0xb, .marks = SKYLAKE},
    {.model = 0x8e, .lastStepping = ANY_STEPPING, .marks = SKYLAKE | HAS_ITS},
    {.model = 0x9e, .lastStepping = 0xc, .marks = SKYLAKE},
    {.model = 0x9e, .lastStepping = ANY_STEPPING, .marks = SKYLAKE | HAS_ITS},
    // Cannon Lake, Comet Lake.
    {.model = 0x66, .lastStepping = ANY_STEPPING, .marks = HAS_RETBLEED},
    {.model = 0xa5, .lastStepping = ANY_STEPPING, .marks = COMET_LAKE},
    {.model = 0xa6, .lastStepping = 0x0, .marks = HAS_MMIO | HAS_RETBLEED | HAS_ITS},
    {.model = 0xa6, .lastStepping = ANY_STEPPING, .marks = COMET_LAKE},
    // Ice Lake and its servers, Tiger Lake, Lakefield, Rocket Lake.
    {.model = 0x7e, .lastStepping = ANY_STEPPING, .marks = COMET_LAKE},
    {.model = 0x6a, .lastStepping = ANY_STEPPING, .marks = HAS_MMIO | HAS_GDS | HAS_ITS},
    {.model = 0x6c, .lastStepping = ANY_STEPPING, .marks = HAS_MMIO | HAS_GDS | HAS_ITS},
    {.model = 0x8c, .lastStepping = ANY_STEPPING, .marks = HAS_GDS | HAS_ITS},
    {.model = 0x8d, .lastStepping = ANY_STEPPING, .marks = HAS_GDS | HAS_ITS},
    {.model = 0x8a, .lastStepping = ANY_STEPPING, .marks = HAS_MMIO | HAS_MMIO_SBDS | HAS_RETBLEED},
    {.model = 0xa7, .lastStepping = ANY_STEPPING, .marks = HAS_MMIO | HAS_RETBLEED | HAS_GDS | HAS_ITS},
    // Alder Lake, Raptor Lake, Gracemont.
    {.model = 0x97, .lastStepping = ANY_STEPPING, .marks = HAS_RFDS},
    {.model = 0x9a, .lastStepping = ANY_STEPPING, .marks = HAS_RFDS},
    {.model = 0xb7, .lastStepping = ANY_STEPPING, .marks = HAS_RFDS},
    {.model = 0xba, .lastStepping = ANY_STEPPING, .marks = HAS_RFDS},
    {.model = 0xbf, .lastStepping = ANY_STEPPING, .marks = HAS_RFDS},
    {.model = 0xbe, .lastStepping = ANY_STEPPING, .marks = HAS_RFDS},
    // Tremont, Goldmont.
    {.model = 0x96, .lastStepping = ANY_STEPPING, .marks = HAS_MMIO | HAS_MMIO_SBDS | HAS_RFDS},
    {.model = 0x9c, .lastStepping = ANY_STEPPING, .marks = HAS_MMIO | HAS_MMIO_SBDS | HAS_RFDS},
    {.model = 0x86, .lastStepping = ANY_STEPPING, .marks = HAS_MMIO | HAS_RFDS},
    {.model = 0x5c, .lastStepping = ANY_STEPPING, .marks = HAS_RFDS},
    {.model = 0x5f, .lastStepping = ANY_STEPPING, .marks = HAS_RFDS},
    {.model = 0x7a, .lastStepping = ANY_STEPPING, .marks = HAS_RFDS},
};

// A revision of microcode for one model and stepping.
struct Microcode {
    uint8_t model;
    uint8_t stepping;
    uint32_t revision;
};

// Linux's spectre_bad_microcodes: Intel's first fixes of January 2018, which could hang or reboot; bad up to these.
static constexpr struct Microcode INTEL_BAD_MICROCODE[] = {
    {.model = 0x9e, .stepping = 0x0b, .revision = 0x80},
    {.model = 0x9e, .stepping = 0x0a, .revision = 0x80},
    {.model = 0x9e, .stepping = 0x09, .revision = 0x80},
    {.model = 0x8e, .stepping = 0x0a, .revision = 0x80},
    {.model = 0x8e, .stepping = 0x09, .revision = 0x80},
    {.model = 0x55, .stepping = 0x03, .revision = 0x0100013e},
    {.model = 0x55, .stepping = 0x04, .revision = 0x0200003c},
    {.model = 0x3d, .stepping = 0x04, .revision = 0x28},
    {.model = 0x47, .stepping = 0x01, .revision = 0x1b},
    {.model = 0x56, .stepping = 0x02, .revision = 0x14},
    {.model = 0x56, .stepping = 0x03, .revision = 0x07000011},
    {.model = 0x4f, .stepping = 0x01, .revision = 0x0b000025},
    {.model = 0x45, .stepping = 0x01, .revision = 0x21},
    {.model = 0x46, .stepping = 0x01, .revision = 0x18},
    {.model = 0x3c, .stepping = 0x03, .revision = 0x23},
    {.model = 0x3f, .stepping = 0x02, .revision = 0x3b},
    {.model = 0x3f, .stepping = 0x04, .revision = 0x10},
    {.model = 0x3e, .stepping = 0x04, .revision = 0x42a},
    {.model = 0x2d, .stepping = 0x06, .revision = 0x61b},
    {.model = 0x2d, .stepping = 0x07, .revision = 0x712},
};

// Linux's amd_tsa_microcode, family 0x19: VERW clears what TSA leaks from these on.
static constexpr struct Microcode AMD_TSA_MICROCODE[] = {
    {.model = 0x01, .stepping = 0x1, .revision = 0x0a0011d7}, {.model = 0x01, .stepping = 0x2, .revision = 0x0a00123b},
    {.model = 0x08, .stepping = 0x2, .revision = 0x0a00820d}, {.model = 0x11, .stepping = 0x1, .revision = 0x0a10114c},
    {.model = 0x11, .stepping = 0x2, .revision = 0x0a10124c}, {.model = 0x18, .stepping = 0x1, .revision = 0x0a108109},
    {.model = 0x21, .stepping = 0x0, .revision = 0x0a20102e}, {.model = 0x21, .stepping = 0x2, .revision = 0x0a201211},
    {.model = 0x44, .stepping = 0x1, .revision = 0x0a404108}, {.model = 0x50, .stepping = 0x0, .revision = 0x0a500012},
    {.model = 0x61, .stepping = 0x2, .revision = 0x0a60120a}, {.model = 0x74, .stepping = 0x1, .revision = 0x0a704108},
    {.model = 0x75, .stepping = 0x2, .revision = 0x0a705208}, {.model = 0x78, .stepping = 0x0, .revision = 0x0a708008},
    {.model = 0x7c, .stepping = 0x0, .revision = 0x0a70c008}, {.model = 0xa0, .stepping = 0x2, .revision = 0x0aa00216},
};

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

static bool says(const struct CpuIdentity *cpu, uint64_t features) {
    return (cpu->features & features) != 0;
}

static bool capable(const struct CpuIdentity *cpu, uint64_t capabilities) {
    return (cpu->archCapabilities & capabilities) != 0;
}

static bool isAmdOrHygon(const struct CpuIdentity *cpu) {
    return cpu->vendor == CPU_VENDOR_AMD || cpu->vendor == CPU_VENDOR_HYGON;
}

static uint16_t intelMarks(const struct CpuIdentity *cpu, const struct IntelModel *rows, size_t count) {
    if (cpu->vendor != CPU_VENDOR_INTEL || cpu->family != INTEL_FAMILY) {
        return 0;
    }
    for (size_t index = 0; index < count; index++) {
        if (rows[index].model == cpu->model && cpu->stepping <= rows[index].lastStepping) {
            return rows[index].marks;
        }
    }
    return 0;
}

static uint16_t freeOf(const struct CpuIdentity *cpu) {
    if (!isAmdOrHygon(cpu)) {
        return intelMarks(cpu, INTEL_FREE, COUNT(INTEL_FREE));
    }
    uint16_t marks = FREE_MELTDOWN | FREE_L1TF | FREE_MDS | FREE_SWAPGS | FREE_BHI;
    bool old = cpu->vendor == CPU_VENDOR_AMD && cpu->family >= 0x0f && cpu->family <= 0x12;
    return old ? marks | FREE_STORE_BYPASS : marks;
}

static uint16_t listedFor(const struct CpuIdentity *cpu) {
    if (cpu->vendor == CPU_VENDOR_HYGON) {
        return cpu->family == 0x18 ? HAS_RETBLEED | HAS_SRSO : 0;
    }
    if (cpu->vendor != CPU_VENDOR_AMD) {
        return intelMarks(cpu, INTEL_LISTED, COUNT(INTEL_LISTED));
    }
    switch (cpu->family) {
    case 0x15:
    case 0x16:
        return HAS_RETBLEED;
    case 0x17:
        return HAS_RETBLEED | HAS_SRSO;
    case 0x19:
    case 0x1a:
        return HAS_SRSO | HAS_TSA;
    default:
        return 0;
    }
}

// The revision listed for this model and stepping, 0 for none.
static uint32_t listedMicrocode(const struct CpuIdentity *cpu, const struct Microcode *rows, size_t count) {
    for (size_t index = 0; index < count; index++) {
        if (rows[index].model == cpu->model && rows[index].stepping == cpu->stepping) {
            return rows[index].revision;
        }
    }
    return 0;
}

static bool within(unsigned value, unsigned first, unsigned last) {
    return value >= first && value <= last;
}

// Linux's X86_FEATURE_ZEN2 to ZEN5 by model (bsp_init_amd); 0 for any other.
static unsigned zenGeneration(const struct CpuIdentity *cpu) {
    unsigned model = cpu->model;
    if (cpu->family == 0x17) {
        bool zen2 = within(model, 0x30, 0x4f) || within(model, 0x60, 0x7f) || within(model, 0x90, 0x91) ||
                    within(model, 0xa0, 0xaf);
        return zen2 ? 2 : 0;
    }
    if (cpu->family == 0x19) {
        if (model <= 0x0f || within(model, 0x20, 0x5f)) {
            return 3;
        }
        return within(model, 0x10, 0x1f) || within(model, 0x60, 0xaf) ? 4 : 0;
    }
    bool zen5 = model <= 0x2f || within(model, 0x40, 0x4f) || within(model, 0x60, 0x7f) || within(model, 0xd0, 0xd7);
    return cpu->family == 0x1a && zen5 ? 5 : 0;
}

bool cpuIsZen2(const struct CpuIdentity *cpu) {
    return cpu->vendor == CPU_VENDOR_AMD && zenGeneration(cpu) == 2;
}

static uint64_t correctedIntel(const struct CpuIdentity *cpu) {
    uint32_t bad =
        cpu->family == INTEL_FAMILY ? listedMicrocode(cpu, INTEL_BAD_MICROCODE, COUNT(INTEL_BAD_MICROCODE)) : 0;
    if (bad == 0 || cpu->microcode > bad) {
        return cpu->features;
    }
    return cpu->features & ~(uint64_t)(CPU_SAYS_SPEC_CTRL | CPU_SAYS_INTEL_STIBP | CPU_SAYS_INTEL_SSBD);
}

static uint64_t correctedAmd(const struct CpuIdentity *cpu) {
    uint64_t features = cpu->features;
    unsigned zen = zenGeneration(cpu);
    // Zen 1 and 2's IBPB always flushed every kind of branch; Zen 3 came before the bit saying it is free of Retbleed.
    if (cpu->family == 0x17 && says(cpu, CPU_SAYS_AMD_IBPB)) {
        features |= CPU_SAYS_IBPB_BRTYPE;
    }
    if (zen == 3) {
        features |= CPU_SAYS_BTC_NO;
    }
    if (zen == 3 || zen == 4) {
        uint32_t needed = listedMicrocode(cpu, AMD_TSA_MICROCODE, COUNT(AMD_TSA_MICROCODE));
        if (needed != 0 && cpu->microcode >= needed) {
            features |= CPU_SAYS_VERW_CLEAR;
        }
    } else if (zen != 5) {
        features |= CPU_SAYS_TSA_SQ_NO | CPU_SAYS_TSA_L1_NO;
    }
    return zen == 5 ? features : features | CPU_SAYS_TSA_FILL_NO;
}

// A hypervisor's microcode revision and model say little of the CPU below, so its words stand.
uint64_t cpuFeaturesCorrected(const struct CpuIdentity *cpu) {
    if (says(cpu, CPU_SAYS_HYPERVISOR)) {
        return cpu->features;
    }
    switch (cpu->vendor) {
    case CPU_VENDOR_INTEL:
        return correctedIntel(cpu);
    case CPU_VENDOR_AMD:
        return correctedAmd(cpu);
    default:
        return cpu->features;
    }
}

bool cpuHasEnhancedIbrs(const struct CpuIdentity *cpu) {
    return capable(cpu, ARCH_CAPABILITIES_IBRS_ALL) || says(cpu, CPU_SAYS_AUTO_IBRS);
}

static bool hasMmioStaleData(const struct CpuIdentity *cpu, uint16_t listed) {
    const uint64_t immune = ARCH_CAPABILITIES_FBSDP_NO | ARCH_CAPABILITIES_PSDP_NO | ARCH_CAPABILITIES_SBDR_SSDP_NO;
    return (listed & HAS_MMIO) != 0 && (cpu->archCapabilities & immune) != immune;
}

// Alder Lake and Raptor Lake desktops have it only in their small cores, which some lack.
static bool hasRfds(const struct CpuIdentity *cpu, uint16_t listed) {
    if (capable(cpu, ARCH_CAPABILITIES_RFDS_NO)) {
        return false;
    }
    if (capable(cpu, ARCH_CAPABILITIES_RFDS_CLEAR)) {
        return true;
    }
    bool maybeOnlyBig = cpu->model == 0x97 || cpu->model == 0xb7;
    return (listed & HAS_RFDS) != 0 && (!maybeOnlyBig || says(cpu, CPU_SAYS_HYBRID | CPU_SAYS_ATOM_CORE));
}

static bool hasIts(const struct CpuIdentity *cpu, uint16_t listed) {
    if (capable(cpu, ARCH_CAPABILITIES_ITS_NO) || cpu->vendor != CPU_VENDOR_INTEL || says(cpu, CPU_SAYS_BHI_CTRL)) {
        return false;
    }
    return says(cpu, CPU_SAYS_HYPERVISOR) || (listed & HAS_ITS) != 0;
}

static bool hasTsa(const struct CpuIdentity *cpu, uint16_t listed) {
    const uint64_t immune = CPU_SAYS_TSA_SQ_NO | CPU_SAYS_TSA_L1_NO | CPU_SAYS_TSA_FILL_NO;
    if (cpu->vendor != CPU_VENDOR_AMD || (cpu->features & immune) == immune) {
        return false;
    }
    return (listed & HAS_TSA) != 0 || (says(cpu, CPU_SAYS_HYPERVISOR) && cpu->family >= 0x17);
}

uint32_t cpuFlaws(const struct CpuIdentity *cpu) {
    uint16_t free = freeOf(cpu);
    if ((free & FREE_SPECULATION) != 0) {
        return 0;
    }
    uint16_t listed = listedFor(cpu);
    bool meltdown = (free & FREE_MELTDOWN) == 0 && !capable(cpu, ARCH_CAPABILITIES_RDCL_NO);
    bool mds = (free & FREE_MDS) == 0 && !capable(cpu, ARCH_CAPABILITIES_MDS_NO);
    const struct {
        uint32_t flaw;
        bool present;
    } found[] = {
        {.flaw = CPU_FLAW_SPECTRE_V1 | CPU_FLAW_SPECTRE_V2, .present = true},
        {.flaw = CPU_FLAW_MELTDOWN, .present = meltdown},
        {.flaw = CPU_FLAW_L1TF, .present = meltdown && (free & FREE_L1TF) == 0},
        {.flaw = CPU_FLAW_SWAPGS, .present = (free & FREE_SWAPGS) == 0},
        {.flaw = CPU_FLAW_STORE_BYPASS,
         .present =
             (free & FREE_STORE_BYPASS) == 0 && !capable(cpu, ARCH_CAPABILITIES_SSB_NO) && !says(cpu, CPU_SAYS_SSB_NO)},
        {.flaw = CPU_FLAW_MDS, .present = mds},
        {.flaw = CPU_FLAW_MSBDS_ONLY, .present = mds && (free & ONLY_MSBDS) != 0},
        {.flaw = CPU_FLAW_TAA,
         .present = !capable(cpu, ARCH_CAPABILITIES_TAA_NO) &&
                    (says(cpu, CPU_SAYS_RTM) || capable(cpu, ARCH_CAPABILITIES_TSX_CTRL))},
        {.flaw = CPU_FLAW_SRBDS,
         .present = (listed & (HAS_SRBDS | HAS_MMIO_SBDS)) != 0 && says(cpu, CPU_SAYS_RDRAND | CPU_SAYS_RDSEED)},
        {.flaw = CPU_FLAW_MMIO_STALE_DATA, .present = hasMmioStaleData(cpu, listed)},
        {.flaw = CPU_FLAW_RETBLEED,
         .present =
             !says(cpu, CPU_SAYS_BTC_NO) && ((listed & HAS_RETBLEED) != 0 || capable(cpu, ARCH_CAPABILITIES_RSBA))},
        {.flaw = CPU_FLAW_SRSO, .present = (listed & HAS_SRSO) != 0 && !says(cpu, CPU_SAYS_SRSO_NO)},
        {.flaw = CPU_FLAW_GDS,
         .present = (listed & HAS_GDS) != 0 && !capable(cpu, ARCH_CAPABILITIES_GDS_NO) && says(cpu, CPU_SAYS_AVX)},
        {.flaw = CPU_FLAW_RFDS, .present = hasRfds(cpu, listed)},
        {.flaw = CPU_FLAW_BHI,
         .present = (free & FREE_BHI) == 0 && (cpuHasEnhancedIbrs(cpu) || says(cpu, CPU_SAYS_HYPERVISOR))},
        {.flaw = CPU_FLAW_ITS, .present = hasIts(cpu, listed)},
        {.flaw = CPU_FLAW_TSA, .present = hasTsa(cpu, listed)},
    };
    uint32_t flaws = 0;
    for (size_t index = 0; index < COUNT(found); index++) {
        flaws |= found[index].present ? found[index].flaw : 0;
    }
    return flaws;
}
