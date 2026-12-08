#include "init/speculation.h"

#include "arch/apic.h"
#include "arch/cpu.h"
#include "arch/fpu.h"
#include "arch/idle.h"
#include "arch/patch.h"
#include "arch/per_core.h"
#include "arch/safe_return.h"
#include "arch/sections.h"
#include "arch/syscall.h"
#include "log/log.h"
#include "sched/kernel_wishes.h"
#include "speculation/speculation.h"

#include <stddef.h>

static constexpr struct CpuidResult NO_LEAF = {};

static const struct {
    uint64_t says;
    struct CpuFeature feature;
} FEATURES[] = {
    {.says = CPU_SAYS_HYPERVISOR, .feature = CPU_HYPERVISOR},
    {.says = CPU_SAYS_SMAP, .feature = CPU_SMAP},
    {.says = CPU_SAYS_FSGSBASE, .feature = CPU_FSGSBASE},
    {.says = CPU_SAYS_AVX, .feature = {.leaf = 1, .reg = CPUID_ECX, .bit = 28}},
    {.says = CPU_SAYS_RTM, .feature = {.leaf = 7, .reg = CPUID_EBX, .bit = 11}},
    {.says = CPU_SAYS_RDRAND, .feature = CPU_RDRAND},
    {.says = CPU_SAYS_RDSEED, .feature = CPU_RDSEED},
    {.says = CPU_SAYS_SRBDS_CTRL, .feature = {.leaf = 7, .reg = CPUID_EDX, .bit = 9}},
    {.says = CPU_SAYS_MD_CLEAR, .feature = {.leaf = 7, .reg = CPUID_EDX, .bit = 10}},
    {.says = CPU_SAYS_HYBRID, .feature = {.leaf = 7, .reg = CPUID_EDX, .bit = 15}},
    {.says = CPU_SAYS_SPEC_CTRL, .feature = {.leaf = 7, .reg = CPUID_EDX, .bit = 26}},
    {.says = CPU_SAYS_INTEL_STIBP, .feature = {.leaf = 7, .reg = CPUID_EDX, .bit = 27}},
    {.says = CPU_SAYS_FLUSH_L1D, .feature = {.leaf = 7, .reg = CPUID_EDX, .bit = 28}},
    {.says = CPU_SAYS_INTEL_SSBD, .feature = {.leaf = 7, .reg = CPUID_EDX, .bit = 31}},
    {.says = CPU_SAYS_AMD_IBPB, .feature = {.leaf = 0x80000008, .reg = CPUID_EBX, .bit = 12}},
    {.says = CPU_SAYS_AMD_IBRS, .feature = {.leaf = 0x80000008, .reg = CPUID_EBX, .bit = 14}},
    {.says = CPU_SAYS_AMD_STIBP, .feature = {.leaf = 0x80000008, .reg = CPUID_EBX, .bit = 15}},
    {.says = CPU_SAYS_STIBP_ALWAYS_ON, .feature = {.leaf = 0x80000008, .reg = CPUID_EBX, .bit = 17}},
    {.says = CPU_SAYS_AMD_SSBD, .feature = {.leaf = 0x80000008, .reg = CPUID_EBX, .bit = 24}},
    {.says = CPU_SAYS_VIRT_SSBD, .feature = {.leaf = 0x80000008, .reg = CPUID_EBX, .bit = 25}},
    {.says = CPU_SAYS_SSB_NO, .feature = {.leaf = 0x80000008, .reg = CPUID_EBX, .bit = 26}},
    {.says = CPU_SAYS_BTC_NO, .feature = {.leaf = 0x80000008, .reg = CPUID_EBX, .bit = 29}},
    {.says = CPU_SAYS_VERW_CLEAR, .feature = {.leaf = 0x80000021, .reg = CPUID_EAX, .bit = 5}},
    {.says = CPU_SAYS_AUTO_IBRS, .feature = {.leaf = 0x80000021, .reg = CPUID_EAX, .bit = 8}},
    {.says = CPU_SAYS_SBPB, .feature = {.leaf = 0x80000021, .reg = CPUID_EAX, .bit = 27}},
    {.says = CPU_SAYS_IBPB_BRTYPE, .feature = {.leaf = 0x80000021, .reg = CPUID_EAX, .bit = 28}},
    {.says = CPU_SAYS_SRSO_NO, .feature = {.leaf = 0x80000021, .reg = CPUID_EAX, .bit = 29}},
    {.says = CPU_SAYS_SRSO_USER_KERNEL_NO, .feature = {.leaf = 0x80000021, .reg = CPUID_EAX, .bit = 30}},
    {.says = CPU_SAYS_TSA_SQ_NO, .feature = {.leaf = 0x80000021, .reg = CPUID_ECX, .bit = 1}},
    {.says = CPU_SAYS_TSA_L1_NO, .feature = {.leaf = 0x80000021, .reg = CPUID_ECX, .bit = 2}},
    {.says = CPU_SAYS_TSA_FILL_NO, .feature = {.leaf = 0x80000021, .reg = CPUID_ECX, .bit = 7}},
    {.says = CPU_SAYS_BTB_CTX_ISOLATION, .feature = {.leaf = 0x80000021, .reg = CPUID_ECX, .bit = 8}},
};

// Linux's wrmsrq_safe: false where the CPU refuses the write with a #GP, which the exception table sends to 2.
static bool tryWriteMsr(uint32_t msr, uint64_t value) {
    bool written = false;
    // clang-format off
    __asm__ volatile("1: wrmsr\n\t"
                     "movb $1, %0\n"
                     "2:\n\t"
                     ".pushsection __ex_table, \"a\"\n\t"
                     ".balign 4\n\t"
                     ".long 1b - .\n\t"
                     ".long 2b - .\n\t"
                     ".popsection"
                     : "+q"(written)
                     : "c"(msr), "a"((uint32_t)value), "d"((uint32_t)(value >> 32))
                     : "memory");
    // clang-format on
    return written;
}

// Linux's rdmsrq_safe, the same way.
static bool tryReadMsr(uint32_t msr, uint64_t *value) {
    bool done = false;
    uint32_t low = 0;
    uint32_t high = 0;
    // clang-format off
    __asm__ volatile("1: rdmsr\n\t"
                     "movb $1, %0\n"
                     "2:\n\t"
                     ".pushsection __ex_table, \"a\"\n\t"
                     ".balign 4\n\t"
                     ".long 1b - .\n\t"
                     ".long 2b - .\n\t"
                     ".popsection"
                     : "+q"(done), "+a"(low), "+d"(high)
                     : "c"(msr));
    // clang-format on
    *value = (uint64_t)high << 32 | low;
    return done;
}

static struct CpuidResult leafOrNone(uint32_t leaf, uint32_t subleaf) {
    return leaf <= cpuid(0, 0).eax ? cpuid(leaf, subleaf) : NO_LEAF;
}

// Leaf 7's third page, the threads a core (one only where leaf 0xb says so), the boot core's kind.
static uint64_t readOtherLeaves(void) {
    uint64_t features = 0;
    if (leafOrNone(7, 0).eax >= 2) {
        uint32_t controls = cpuid(7, 2).edx;
        features |= (controls >> 2 & 1) != 0 ? CPU_SAYS_RRSBA_CTRL : 0;
        features |= (controls >> 4 & 1) != 0 ? CPU_SAYS_BHI_CTRL : 0;
    }
    features |= (leafOrNone(0xb, 0).ebx & 0xffff) != 1 ? CPU_SAYS_SMT : 0;
    features |= cpuIsIntel() && leafOrNone(0x1a, 0).eax >> 24 == 0x20 ? CPU_SAYS_ATOM_CORE : 0;
    return features;
}

static uint64_t readFeatures(void) {
    uint64_t features = readOtherLeaves();
    for (size_t index = 0; index < sizeof(FEATURES) / sizeof(FEATURES[0]); index++) {
        features |= cpuHas(FEATURES[index].feature) ? FEATURES[index].says : 0;
    }
    return features;
}

struct CpuIdentity speculationReadCpu(void) {
    struct CpuIdentity cpu = {
        .vendor = cpuVendorOf(cpuid(0, 0)),
        .family = cpuFamily(),
        .model = cpuModel(),
        .stepping = cpuStepping(),
        .archCapabilities = cpuHas(CPU_ARCH_CAPABILITIES) ? cpuReadMsr(MSR_ARCH_CAPABILITIES) : 0,
        .features = readFeatures(),
    };
    // A hypervisor's revision is not looked at, and its MSRs may be missing.
    bool real = (cpu.features & CPU_SAYS_HYPERVISOR) == 0;
    if (real &&
        ((cpu.features & CPU_SAYS_SRBDS_CTRL) != 0 || (cpu.archCapabilities & ARCH_CAPABILITIES_GDS_CTRL) != 0)) {
        cpu.microcodeOptions = cpuReadMsr(MSR_MCU_OPT_CTRL);
    }
    if (real && cpu.vendor == CPU_VENDOR_INTEL) {
        cpu.microcode = cpuIntelMicrocode();
    } else if (real && cpu.vendor == CPU_VENDOR_AMD) {
        cpu.microcode = cpuAmdMicrocode();
        // Zen 3 and 4 got SRSO's microcode without a CPUID bit: it is there if it takes the new command.
        if (cpu.family >= 0x19 && (cpu.features & CPU_SAYS_IBPB_BRTYPE) == 0 &&
            tryWriteMsr(MSR_PRED_CMD, PRED_CMD_SBPB)) {
            cpu.features |= CPU_SAYS_IBPB_BRTYPE | CPU_SAYS_SBPB;
        }
    }
    cpu.features = cpuFeaturesCorrected(&cpu);
    return cpu;
}

// test-ibrs's and test-wishes's stand-in for IA32_SPEC_CTRL, and bits no defence uses, in both halves, so one lost
// shows too.
static constexpr uint32_t MSR_TSC_AUX = 0xc0000103;
static constexpr uint64_t STAND_IN_BITS = 1ull << 33 | 1ull << 20;

static void useStandIn(void) {
    ibrsRegister = MSR_TSC_AUX;
    speculationDefences.branchesSet = STAND_IN_BITS;
    speculationDefences.branchesClear = SPEC_CTRL_DEFENCES;
}

static void standInForIbrs(void) {
    useStandIn();
    speculationDefences.ibrsAtEntry = true;
    speculationDefences.branchesSet |= SPEC_CTRL_IBRS;
    speculationDefences.branchesClear &= ~SPEC_CTRL_IBRS;
    if (speculationDefences.indirectForm == INDIRECT_RETPOLINE) {
        speculationDefences.indirectForm = INDIRECT_PLAIN;
    }
}

static void standInForWishes(void) {
    if (ibrsRegister != MSR_TSC_AUX) {
        useStandIn();
    }
    speculationDefences.ibpb = USER_BRANCHES_PRCTL;
    speculationDefences.stibp = USER_BRANCHES_PRCTL;
    speculationDefences.storeBypass = STORE_BYPASS_PRCTL;
    speculationDefences.storeBypassWay = STORE_BYPASS_BY_SPEC_CTRL;
}

// Linux's bsp_init_amd: where LS_CFG cannot be read, store bypass stays on.
static void startStoreBypass(void) {
    if (speculationDefences.storeBypassWay == STORE_BYPASS_BY_LS_CFG && !tryReadMsr(MSR_LS_CFG, &wishesLsCfgBase)) {
        speculationDefences.storeBypass = STORE_BYPASS_NONE;
        speculationDefences.storeBypassWay = STORE_BYPASS_NO_WAY;
    }
}

void speculationDecide(const struct CpuIdentity *cpu, bool isolated, struct SpeculationTests tests) {
    speculationDefences = speculationChoose(cpu, &speculationAsked, isolated);
    bool standIn = !speculationDefences.ibrsAtEntry && !speculationDefences.ibpbAtEntry &&
                   (cpu->features & CPU_SAYS_HYPERVISOR) != 0;
    if (standIn && tests.ibrs) {
        standInForIbrs();
    }
    if (standIn && tests.wishes) {
        standInForWishes();
    }
    startStoreBypass();
    cpuIdleClearsBuffers = speculationDefences.clearBuffersIdle;
    if (speculationDefences.gds == BUFFERS_FORCED) {
        fpuStartBoot(false);
    }
    speculationStartCore();
}

// The value written, 0 for none. Read back, as Linux: a core the firmware locked while the boot core's was not ignores
// the write.
static uint64_t setSwitches(const char *name, uint32_t msr, uint64_t set, uint64_t clear) {
    if ((set | clear) == 0) {
        return 0;
    }
    uint64_t wanted = (cpuReadMsr(msr) & ~clear) | set;
    cpuWriteMsr(msr, wanted);
    uint64_t now = cpuReadMsr(msr);
    if (now != wanted) {
        logWarning("speculation: core %u kept %s at %#llx, %#llx written", thisCoreNumber(), name,
                   (unsigned long long)now, (unsigned long long)wanted);
    }
    return wanted;
}

// Linux's msr_set_bit, which says nothing where the CPU refuses.
static void setZen2Switch(void) {
    uint64_t value;
    if (tryReadMsr(MSR_ZEN2_BRANCHES, &value)) {
        tryWriteMsr(MSR_ZEN2_BRANCHES, value | ZEN2_BRANCHES_ONLY_REAL);
    }
}

void speculationStartCore(void) {
    if (speculationDefences.zen2BranchesOnlyReal) {
        setZen2Switch();
    }
    setSwitches("EFER", MSR_EFER, speculationDefences.automaticIbrs ? EFER_AUTOMATIC_IBRS : 0, 0);
    ibrsSetCoreValue(
        setSwitches("SPEC_CTRL", ibrsRegister, speculationDefences.branchesSet, speculationDefences.branchesClear));
    setSwitches("MCU_OPT_CTRL", MSR_MCU_OPT_CTRL, speculationDefences.microcodeSet, speculationDefences.microcodeClear);
    if (speculationDefences.storeBypass == STORE_BYPASS_DISABLE) {
        wishesWriteStoreBypass(true);
    }
}

uint32_t speculationPatches(void) {
    return (speculationDefences.fenceSwapgsUser ? 1u << PATCH_FENCE_SWAPGS_USER : 0) |
           (speculationDefences.fenceSwapgsKernel ? 1u << PATCH_FENCE_SWAPGS_KERNEL : 0) |
           (speculationDefences.clearBuffers ? 1u << PATCH_VERW : 0) |
           (speculationDefences.bhi == BHI_LOOP ? 1u << PATCH_BRANCH_HISTORY : 0) |
           (speculationDefences.fillReturns ? 0 : 1u << PATCH_SKIP_RETURN_FILL) |
           (speculationDefences.ibrsAtEntry ? 1u << PATCH_IBRS : 0) |
           (speculationDefences.ibpbAtEntry ? 1u << PATCH_IBPB : 0);
}

enum IndirectForm speculationIndirectForm(void) {
    return speculationDefences.indirectForm;
}

bool speculationAvoidsFirstHalf(void) {
    return speculationDefences.its;
}

enum ReturnForm speculationReturnForm(void) {
    return speculationDefences.returnForm;
}

bool speculationIbrsHeld(void) {
    return !speculationDefences.ibrsAtEntry || cpuReadMsr(ibrsRegister) == ibrsCoreValue();
}

uint32_t speculationStandInValue(void) {
    return ibrsRegister == MSR_TSC_AUX ? (uint32_t)STAND_IN_BITS : 0;
}

uint32_t speculationIbrsTestUserValue(void) {
    return speculationDefences.ibrsAtEntry ? speculationStandInValue() : 0;
}

void speculationReport(void) {
    logInfo("speculation: defences chosen for this CPU");
    speculationLog(&kernelLog, &speculationDefences);
    if (cpuIdleClearsBuffers) {
        logInfo("speculation: VERW before a core idles");
    }
}
