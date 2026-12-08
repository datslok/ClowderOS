// Which speculation flaws a CPU has (docs/research/SPECULATION.md), as Linux's cpu_set_bug_bits: lists by model, and
// what the CPU says of itself. Pure, so tests hand in made-up CPUs. Flaws only a virtual machine's guest can use are
// left out, as there are no guests.
#pragma once

#include "arch/cpu.h"

#include <stdint.h>

// What the CPU and its microcode say they have, a bit each in CpuIdentity's features; Linux's names behind each.
enum CpuSpeculationFeature : uint64_t {
    CPU_SAYS_HYPERVISOR = 1ull << 0,
    CPU_SAYS_SMAP = 1ull << 1,
    CPU_SAYS_FSGSBASE = 1ull << 2,
    CPU_SAYS_AVX = 1ull << 3,
    CPU_SAYS_RTM = 1ull << 4,
    CPU_SAYS_RDRAND = 1ull << 5,
    CPU_SAYS_RDSEED = 1ull << 6,
    CPU_SAYS_HYBRID = 1ull << 7,
    // Intel's: VERW clears the buffers, the L1D flush, SRBDS's switch, and SPEC_CTRL's bits.
    CPU_SAYS_MD_CLEAR = 1ull << 8,
    CPU_SAYS_FLUSH_L1D = 1ull << 9,
    CPU_SAYS_SRBDS_CTRL = 1ull << 10,
    CPU_SAYS_SPEC_CTRL = 1ull << 11,
    CPU_SAYS_INTEL_STIBP = 1ull << 12,
    CPU_SAYS_INTEL_SSBD = 1ull << 13,
    CPU_SAYS_RRSBA_CTRL = 1ull << 14,
    CPU_SAYS_BHI_CTRL = 1ull << 15,
    // AMD's.
    CPU_SAYS_AMD_IBPB = 1ull << 16,
    CPU_SAYS_AMD_IBRS = 1ull << 17,
    CPU_SAYS_AMD_STIBP = 1ull << 18,
    CPU_SAYS_STIBP_ALWAYS_ON = 1ull << 19,
    CPU_SAYS_AMD_SSBD = 1ull << 20,
    CPU_SAYS_VIRT_SSBD = 1ull << 21,
    CPU_SAYS_SSB_NO = 1ull << 22,
    CPU_SAYS_BTC_NO = 1ull << 23,
    CPU_SAYS_VERW_CLEAR = 1ull << 24,
    CPU_SAYS_AUTO_IBRS = 1ull << 25,
    CPU_SAYS_SBPB = 1ull << 26,
    CPU_SAYS_IBPB_BRTYPE = 1ull << 27,
    CPU_SAYS_SRSO_NO = 1ull << 28,
    CPU_SAYS_SRSO_USER_KERNEL_NO = 1ull << 29,
    CPU_SAYS_TSA_SQ_NO = 1ull << 30,
    CPU_SAYS_TSA_L1_NO = 1ull << 31,
    CPU_SAYS_TSA_FILL_NO = 1ull << 32,
    CPU_SAYS_BTB_CTX_ISOLATION = 1ull << 33,
    // Two threads a core, or no telling; a boot core of Intel's small kind.
    CPU_SAYS_SMT = 1ull << 34,
    CPU_SAYS_ATOM_CORE = 1ull << 35,
};

// IA32_ARCH_CAPABILITIES' bits (MSR 0x10a, arch/apic.h), Linux's ARCH_CAP_*: flaws the CPU does not have (_NO), and
// what its microcode can do.
static constexpr uint64_t ARCH_CAPABILITIES_RDCL_NO = 1ull << 0;
static constexpr uint64_t ARCH_CAPABILITIES_IBRS_ALL = 1ull << 1;
static constexpr uint64_t ARCH_CAPABILITIES_RSBA = 1ull << 2;
static constexpr uint64_t ARCH_CAPABILITIES_SSB_NO = 1ull << 4;
static constexpr uint64_t ARCH_CAPABILITIES_MDS_NO = 1ull << 5;
static constexpr uint64_t ARCH_CAPABILITIES_TSX_CTRL = 1ull << 7;
static constexpr uint64_t ARCH_CAPABILITIES_TAA_NO = 1ull << 8;
static constexpr uint64_t ARCH_CAPABILITIES_SBDR_SSDP_NO = 1ull << 13;
static constexpr uint64_t ARCH_CAPABILITIES_FBSDP_NO = 1ull << 14;
static constexpr uint64_t ARCH_CAPABILITIES_PSDP_NO = 1ull << 15;
static constexpr uint64_t ARCH_CAPABILITIES_FB_CLEAR = 1ull << 17;
static constexpr uint64_t ARCH_CAPABILITIES_RRSBA = 1ull << 19;
static constexpr uint64_t ARCH_CAPABILITIES_GDS_CTRL = 1ull << 25;
static constexpr uint64_t ARCH_CAPABILITIES_GDS_NO = 1ull << 26;
static constexpr uint64_t ARCH_CAPABILITIES_RFDS_NO = 1ull << 27;
static constexpr uint64_t ARCH_CAPABILITIES_RFDS_CLEAR = 1ull << 28;
static constexpr uint64_t ARCH_CAPABILITIES_ITS_NO = 1ull << 62;

// IA32_SPEC_CTRL: how the CPU may guess branches, Linux's SPEC_CTRL_*. RETURNS_FROM_STACK (RRSBA_DIS_S): the kernel's
// returns guessed from the return predictor alone. HISTORY_OFF (BHI_DIS_S): the kernel's jumps not by programs'
// history.
static constexpr uint32_t MSR_SPEC_CTRL = 0x48;
static constexpr uint64_t SPEC_CTRL_IBRS = 1ull << 0;
static constexpr uint64_t SPEC_CTRL_STIBP = 1ull << 1;
static constexpr uint64_t SPEC_CTRL_SSBD = 1ull << 2;
static constexpr uint64_t SPEC_CTRL_RETURNS_FROM_STACK = 1ull << 6;
static constexpr uint64_t SPEC_CTRL_HISTORY_OFF = 1ull << 10;
static constexpr uint64_t SPEC_CTRL_DEFENCES =
    SPEC_CTRL_IBRS | SPEC_CTRL_STIBP | SPEC_CTRL_SSBD | SPEC_CTRL_RETURNS_FROM_STACK | SPEC_CTRL_HISTORY_OFF;

// AMD's store bypass switch before it was in IA32_SPEC_CTRL: a hypervisor's register, with SPEC_CTRL_SSBD, and a bit of
// LS_CFG that differs by family.
static constexpr uint32_t MSR_VIRT_SPEC_CTRL = 0xc001011f;
static constexpr uint32_t MSR_LS_CFG = 0xc0011020;

// Zen 2's switch for guessing no branches where the code has none, Linux's MSR_ZEN2_SPECTRAL_CHICKEN.
static constexpr uint32_t MSR_ZEN2_BRANCHES = 0xc00110e3;
static constexpr uint64_t ZEN2_BRANCHES_ONLY_REAL = 1ull << 1;

// IA32_MCU_OPT_CTRL: the off switches of the defences microcode makes itself, Linux's RNGDS_MITG_DIS (SRBDS) and
// GDS_MITG_DIS, and GDS_MITG_LOCKED: the firmware has locked GDS's on.
static constexpr uint32_t MSR_MCU_OPT_CTRL = 0x123;
static constexpr uint64_t MCU_OPT_SRBDS_OFF = 1ull << 0;
static constexpr uint64_t MCU_OPT_GDS_OFF = 1ull << 4;
static constexpr uint64_t MCU_OPT_GDS_LOCKED = 1ull << 5;

// archCapabilities is IA32_ARCH_CAPABILITIES, microcodeOptions IA32_MCU_OPT_CTRL, 0 where the CPU lacks it.
struct CpuIdentity {
    enum CpuVendor vendor;
    unsigned family;
    unsigned model;
    unsigned stepping;
    uint32_t microcode;
    uint64_t archCapabilities;
    uint64_t microcodeOptions;
    uint64_t features;
};

// Linux's X86_BUG_* of the same names.
enum CpuFlaw : uint32_t {
    CPU_FLAW_MELTDOWN = 1u << 0,
    CPU_FLAW_SPECTRE_V1 = 1u << 1,
    CPU_FLAW_SWAPGS = 1u << 2,
    CPU_FLAW_SPECTRE_V2 = 1u << 3,
    CPU_FLAW_STORE_BYPASS = 1u << 4,
    CPU_FLAW_L1TF = 1u << 5,
    CPU_FLAW_MDS = 1u << 6,
    CPU_FLAW_MSBDS_ONLY = 1u << 7,
    CPU_FLAW_TAA = 1u << 8,
    CPU_FLAW_SRBDS = 1u << 9,
    CPU_FLAW_MMIO_STALE_DATA = 1u << 10,
    CPU_FLAW_RETBLEED = 1u << 11,
    CPU_FLAW_SRSO = 1u << 12,
    CPU_FLAW_GDS = 1u << 13,
    CPU_FLAW_RFDS = 1u << 14,
    CPU_FLAW_BHI = 1u << 15,
    CPU_FLAW_ITS = 1u << 16,
    CPU_FLAW_TSA = 1u << 17,
};

// What Linux adds to or takes from the CPU's own words before judging it: Zen 3 without BTC_NO, the microcode TSA's
// VERW needs, Zen 1 and 2's IBPB, Intel's withdrawn microcode of early 2018.
uint64_t cpuFeaturesCorrected(const struct CpuIdentity *cpu);

// The flaws as a set of CpuFlaw; cpu's features already corrected.
uint32_t cpuFlaws(const struct CpuIdentity *cpu);

// By Linux's model ranges.
bool cpuIsZen2(const struct CpuIdentity *cpu);

// Enhanced IBRS, or AMD's Automatic IBRS: set once, not at each entry.
bool cpuHasEnhancedIbrs(const struct CpuIdentity *cpu);
