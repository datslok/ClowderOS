#include "arch/cpu_flaws.h"
#include "test.h"

// Which CPU has which speculation flaw, as Linux's cpu_set_bug_bits and its two lists (Dec 7, 2026's master).

static struct CpuIdentity intel(unsigned model, unsigned stepping) {
    return (struct CpuIdentity){.vendor = CPU_VENDOR_INTEL, .family = 6, .model = model, .stepping = stepping};
}

static struct CpuIdentity amd(unsigned family, unsigned model) {
    return (struct CpuIdentity){.vendor = CPU_VENDOR_AMD, .family = family, .model = model};
}

static bool has(struct CpuIdentity cpu, uint32_t flaw) {
    return (cpuFlaws(&cpu) & flaw) != 0;
}

static bool hasSaying(struct CpuIdentity cpu, uint64_t features, uint64_t capabilities, uint32_t flaw) {
    cpu.features = features;
    cpu.archCapabilities = capabilities;
    return has(cpu, flaw);
}

static struct CpuIdentity corrected(struct CpuIdentity cpu) {
    cpu.features = cpuFeaturesCorrected(&cpu);
    return cpu;
}

static constexpr uint32_t EVERY_CPU = CPU_FLAW_SPECTRE_V1 | CPU_FLAW_SPECTRE_V2;
static constexpr uint32_t OLD_INTEL =
    EVERY_CPU | CPU_FLAW_MELTDOWN | CPU_FLAW_L1TF | CPU_FLAW_SWAPGS | CPU_FLAW_STORE_BYPASS | CPU_FLAW_MDS;

TEST(aKabyLakesFlaws) {
    struct CpuIdentity cpu = intel(0x8e, 9);
    cpu.features = CPU_SAYS_AVX | CPU_SAYS_RDRAND | CPU_SAYS_SMT;
    const uint32_t flaws = OLD_INTEL | CPU_FLAW_MMIO_STALE_DATA | CPU_FLAW_RETBLEED | CPU_FLAW_GDS | CPU_FLAW_SRBDS;
    CHECK_EQUAL(cpuFlaws(&cpu), flaws);
    // The same number from stepping 0xc on is a later CPU, with ITS too.
    cpu.stepping = 0xb;
    CHECK_EQUAL(cpuFlaws(&cpu), flaws);
    cpu.stepping = 0xc;
    CHECK_EQUAL(cpuFlaws(&cpu), flaws | CPU_FLAW_ITS);
}

TEST(aZen4sFlaws) {
    struct CpuIdentity cpu = amd(0x19, 0x61);
    cpu.features = CPU_SAYS_AUTO_IBRS | CPU_SAYS_BTC_NO | CPU_SAYS_AVX | CPU_SAYS_RDRAND;
    cpu = corrected(cpu);
    CHECK_EQUAL(cpuFlaws(&cpu), EVERY_CPU | CPU_FLAW_STORE_BYPASS | CPU_FLAW_SRSO | CPU_FLAW_TSA);
}

TEST(meltdownIsEveryCpuButLinuxsList) {
    CHECK(has((struct CpuIdentity){.vendor = CPU_VENDOR_OTHER, .family = 6, .model = 0x1c}, CPU_FLAW_MELTDOWN));
    CHECK(has(intel(0x37, 0), CPU_FLAW_MELTDOWN));
    CHECK(!has(amd(0x0f, 0x41), CPU_FLAW_MELTDOWN));
    CHECK(!has((struct CpuIdentity){.vendor = CPU_VENDOR_HYGON, .family = 0x18}, CPU_FLAW_MELTDOWN));
    // The Atoms running in order have no flaw at all; the same model number in another family is another CPU.
    const unsigned atoms[] = {0x1c, 0x26, 0x27, 0x35, 0x36};
    for (size_t index = 0; index < sizeof(atoms) / sizeof(atoms[0]); index++) {
        const struct CpuIdentity atom = intel(atoms[index], 0);
        CHECK_EQUAL(cpuFlaws(&atom), 0u);
    }
    CHECK(has((struct CpuIdentity){.vendor = CPU_VENDOR_INTEL, .family = 15, .model = 0x1c}, CPU_FLAW_MELTDOWN));
    // L1TF goes with it; any other bit says nothing of it.
    const uint32_t both = CPU_FLAW_MELTDOWN | CPU_FLAW_L1TF;
    CHECK(!hasSaying(intel(0x7e, 0), 0, ARCH_CAPABILITIES_RDCL_NO, both));
    CHECK(hasSaying(intel(0x8e, 0), 0, ~ARCH_CAPABILITIES_RDCL_NO, CPU_FLAW_MELTDOWN));
    CHECK(!has(intel(0x37, 0), CPU_FLAW_L1TF));
}

TEST(listedAtomsAreFreeOfSome) {
    const struct CpuIdentity silvermont = intel(0x37, 8);
    CHECK_EQUAL(cpuFlaws(&silvermont), EVERY_CPU | CPU_FLAW_MELTDOWN | CPU_FLAW_MDS | CPU_FLAW_MSBDS_ONLY);
    const struct CpuIdentity airmontNp = intel(0x75, 0);
    CHECK_EQUAL(cpuFlaws(&airmontNp), EVERY_CPU | CPU_FLAW_MELTDOWN | CPU_FLAW_MDS);
    const struct CpuIdentity goldmont = intel(0x5c, 9);
    CHECK_EQUAL(cpuFlaws(&goldmont), EVERY_CPU | CPU_FLAW_MELTDOWN | CPU_FLAW_STORE_BYPASS | CPU_FLAW_RFDS);
}

TEST(aCpusOwnWordFreesIt) {
    const uint64_t ssbNo = ARCH_CAPABILITIES_SSB_NO;
    CHECK(!hasSaying(intel(0x8e, 9), 0, ssbNo, CPU_FLAW_STORE_BYPASS));
    CHECK(!hasSaying(amd(0x19, 0x61), CPU_SAYS_SSB_NO, 0, CPU_FLAW_STORE_BYPASS));
    CHECK(!has(amd(0x12, 0), CPU_FLAW_STORE_BYPASS));
    CHECK(has(amd(0x14, 0), CPU_FLAW_STORE_BYPASS));
    CHECK(!hasSaying(intel(0x8e, 9), 0, ARCH_CAPABILITIES_MDS_NO, CPU_FLAW_MDS));
    CHECK(!hasSaying(intel(0x37, 8), 0, ARCH_CAPABILITIES_MDS_NO, CPU_FLAW_MSBDS_ONLY));
    // MMIO Stale Data takes all three bits.
    const uint64_t two = ARCH_CAPABILITIES_FBSDP_NO | ARCH_CAPABILITIES_PSDP_NO;
    CHECK(hasSaying(intel(0x8e, 9), 0, two, CPU_FLAW_MMIO_STALE_DATA));
    CHECK(!hasSaying(intel(0x8e, 9), 0, two | ARCH_CAPABILITIES_SBDR_SSDP_NO, CPU_FLAW_MMIO_STALE_DATA));
    CHECK(!hasSaying(intel(0x8e, 9), CPU_SAYS_AVX, ARCH_CAPABILITIES_GDS_NO, CPU_FLAW_GDS));
    CHECK(!hasSaying(intel(0x8e, 9), 0, 0, CPU_FLAW_GDS | CPU_FLAW_SRBDS));
    CHECK(hasSaying(intel(0x7e, 5), CPU_SAYS_RDSEED, 0, CPU_FLAW_SRBDS));
    CHECK(!hasSaying(amd(0x1a, 0x44), CPU_SAYS_SRSO_NO, 0, CPU_FLAW_SRSO));
}

TEST(taaNeedsTransactions) {
    CHECK(!has(intel(0x8e, 9), CPU_FLAW_TAA));
    CHECK(hasSaying(intel(0x8e, 9), CPU_SAYS_RTM, 0, CPU_FLAW_TAA));
    CHECK(hasSaying(intel(0x8e, 9), 0, ARCH_CAPABILITIES_TSX_CTRL, CPU_FLAW_TAA));
    CHECK(!hasSaying(intel(0x8e, 9), CPU_SAYS_RTM, ARCH_CAPABILITIES_TAA_NO, CPU_FLAW_TAA));
}

TEST(retbleedIsListedOrSaid) {
    CHECK(!has(intel(0x3c, 3), CPU_FLAW_RETBLEED));
    CHECK(hasSaying(intel(0x3c, 3), 0, ARCH_CAPABILITIES_RSBA, CPU_FLAW_RETBLEED));
    CHECK(has(amd(0x17, 0x71), CPU_FLAW_RETBLEED));
    CHECK(has(amd(0x15, 0x2), CPU_FLAW_RETBLEED));
    CHECK(!hasSaying(amd(0x17, 0xa0), CPU_SAYS_BTC_NO, 0, CPU_FLAW_RETBLEED));
    const struct CpuIdentity hygon = {.vendor = CPU_VENDOR_HYGON, .family = 0x18};
    CHECK_EQUAL(cpuFlaws(&hygon), EVERY_CPU | CPU_FLAW_STORE_BYPASS | CPU_FLAW_RETBLEED | CPU_FLAW_SRSO);
}

// Alder Lake's desktop number: only with small cores, unless the microcode says either way.
TEST(rfdsIsInTheSmallCores) {
    CHECK(!has(intel(0x97, 2), CPU_FLAW_RFDS));
    CHECK(hasSaying(intel(0x97, 2), CPU_SAYS_HYBRID, 0, CPU_FLAW_RFDS));
    CHECK(hasSaying(intel(0xb7, 1), CPU_SAYS_ATOM_CORE, 0, CPU_FLAW_RFDS));
    CHECK(has(intel(0x9a, 3), CPU_FLAW_RFDS));
    CHECK(!hasSaying(intel(0x9a, 3), 0, ARCH_CAPABILITIES_RFDS_NO | ARCH_CAPABILITIES_RFDS_CLEAR, CPU_FLAW_RFDS));
    CHECK(hasSaying(intel(0x8e, 9), 0, ARCH_CAPABILITIES_RFDS_CLEAR, CPU_FLAW_RFDS));
}

// Under a hypervisor the CPU below may be another, so BHI, ITS and TSA are taken as there.
TEST(aHypervisorMayHideAFlaw) {
    CHECK(!has(intel(0x8e, 9), CPU_FLAW_BHI | CPU_FLAW_ITS));
    CHECK(hasSaying(intel(0x8e, 9), CPU_SAYS_HYPERVISOR, 0, CPU_FLAW_BHI));
    CHECK(hasSaying(intel(0x8e, 9), CPU_SAYS_HYPERVISOR, 0, CPU_FLAW_ITS));
    CHECK(hasSaying(intel(0x97, 2), 0, ARCH_CAPABILITIES_IBRS_ALL, CPU_FLAW_BHI));
    CHECK(!hasSaying(amd(0x19, 0x61), CPU_SAYS_HYPERVISOR | CPU_SAYS_AUTO_IBRS, 0, CPU_FLAW_BHI | CPU_FLAW_ITS));
    CHECK(!hasSaying(intel(0x8e, 0xc), 0, ARCH_CAPABILITIES_ITS_NO, CPU_FLAW_ITS));
    CHECK(!hasSaying(intel(0x8e, 0xc), CPU_SAYS_BHI_CTRL, 0, CPU_FLAW_ITS));
    CHECK(hasSaying(amd(0x17, 0x71), CPU_SAYS_HYPERVISOR, 0, CPU_FLAW_TSA));
    CHECK(!hasSaying(amd(0x0f, 0x6b), CPU_SAYS_HYPERVISOR, 0, CPU_FLAW_TSA));
}

TEST(tsaIsZen3To5s) {
    CHECK(has(corrected(amd(0x19, 0x21)), CPU_FLAW_TSA));
    CHECK(has(corrected(amd(0x1a, 0x44)), CPU_FLAW_TSA));
    // Zen 6, by Linux's model ranges, and Zen 2.
    CHECK(!has(corrected(amd(0x1a, 0x50)), CPU_FLAW_TSA));
    CHECK(!has(corrected(amd(0x17, 0x71)), CPU_FLAW_TSA));
    const uint64_t two = CPU_SAYS_TSA_SQ_NO | CPU_SAYS_TSA_L1_NO;
    CHECK(hasSaying(amd(0x1a, 0x44), two, 0, CPU_FLAW_TSA));
    CHECK(!hasSaying(amd(0x1a, 0x44), two | CPU_SAYS_TSA_FILL_NO, 0, CPU_FLAW_TSA));
}

static bool verwClears(unsigned model, unsigned stepping, uint32_t microcode, uint64_t features) {
    struct CpuIdentity cpu = amd(0x19, model);
    cpu.stepping = stepping;
    cpu.microcode = microcode;
    cpu.features = features;
    return (cpuFeaturesCorrected(&cpu) & CPU_SAYS_VERW_CLEAR) != 0;
}

TEST(tsasVerwNeedsItsMicrocode) {
    CHECK(verwClears(0x61, 2, 0x0a60120a, 0));
    CHECK(!verwClears(0x61, 2, 0x0a601209, 0));
    CHECK(verwClears(0x21, 2, 0x0a201211, 0));
    // A stepping not listed, and a hypervisor's made-up revision.
    CHECK(!verwClears(0x61, 1, UINT32_MAX, 0));
    CHECK(!verwClears(0x61, 2, UINT32_MAX, CPU_SAYS_HYPERVISOR));
}

TEST(amdsMissingBitsAreFilledIn) {
    CHECK((corrected(amd(0x19, 0x21)).features & CPU_SAYS_BTC_NO) != 0);
    CHECK((corrected(amd(0x19, 0x61)).features & CPU_SAYS_BTC_NO) == 0);
    struct CpuIdentity zen2 = amd(0x17, 0x71);
    CHECK((corrected(zen2).features & CPU_SAYS_IBPB_BRTYPE) == 0);
    zen2.features = CPU_SAYS_AMD_IBPB;
    CHECK((corrected(zen2).features & CPU_SAYS_IBPB_BRTYPE) != 0);
}

// bsp_init_amd's ranges, each end and the model past it.
TEST(zen2IsLinuxsModels) {
    const unsigned zen2[] = {0x30, 0x4f, 0x60, 0x7f, 0x90, 0x91, 0xa0, 0xaf};
    const unsigned others[] = {0x00, 0x2f, 0x50, 0x5f, 0x80, 0x8f, 0x92, 0x9f, 0xb0};
    for (size_t index = 0; index < sizeof(zen2) / sizeof(zen2[0]); index++) {
        struct CpuIdentity cpu = amd(0x17, zen2[index]);
        CHECK(cpuIsZen2(&cpu));
    }
    for (size_t index = 0; index < sizeof(others) / sizeof(others[0]); index++) {
        struct CpuIdentity cpu = amd(0x17, others[index]);
        CHECK(!cpuIsZen2(&cpu));
    }
    struct CpuIdentity cpu = amd(0x19, 0x71);
    CHECK(!cpuIsZen2(&cpu));
    cpu = amd(0x17, 0x71);
    cpu.vendor = CPU_VENDOR_INTEL;
    CHECK(!cpuIsZen2(&cpu));
}

TEST(intelsWithdrawnMicrocodeIsNotTrusted) {
    const uint64_t control = CPU_SAYS_SPEC_CTRL | CPU_SAYS_INTEL_STIBP | CPU_SAYS_INTEL_SSBD;
    struct CpuIdentity cpu = intel(0x8e, 9);
    cpu.features = control | CPU_SAYS_AVX;
    cpu.microcode = 0x80;
    CHECK_EQUAL(cpuFeaturesCorrected(&cpu), (uint64_t)CPU_SAYS_AVX);
    cpu.microcode = 0x81;
    CHECK_EQUAL(cpuFeaturesCorrected(&cpu), cpu.features);
    cpu.microcode = 0x80;
    cpu.features |= CPU_SAYS_HYPERVISOR;
    CHECK_EQUAL(cpuFeaturesCorrected(&cpu), cpu.features);
}
