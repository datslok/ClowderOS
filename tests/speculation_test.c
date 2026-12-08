#include "arch/safe_return.h"
#include "log/log.h"
#include "log_helpers.h"
#include "speculation/speculation.h"
#include "test.h"

#include <string.h>

// The defence chosen for each flaw, as Linux's cpu_select_mitigations (Dec 7, 2026's master, without KVM).

static constexpr uint64_t INTEL_CONTROL =
    CPU_SAYS_SPEC_CTRL | CPU_SAYS_INTEL_STIBP | CPU_SAYS_INTEL_SSBD | CPU_SAYS_MD_CLEAR | CPU_SAYS_FLUSH_L1D;
static constexpr uint64_t AMD_CONTROL = CPU_SAYS_AMD_IBPB | CPU_SAYS_AMD_IBRS | CPU_SAYS_AMD_STIBP | CPU_SAYS_AMD_SSBD;

// Kaby Lake with Intel's newest microcode.
static const struct CpuIdentity KABY_LAKE = {
    .vendor = CPU_VENDOR_INTEL,
    .family = 6,
    .model = 0x8e,
    .stepping = 9,
    .archCapabilities = ARCH_CAPABILITIES_GDS_CTRL,
    .features = INTEL_CONTROL | CPU_SAYS_SRBDS_CTRL | CPU_SAYS_AVX | CPU_SAYS_RDRAND | CPU_SAYS_SMAP |
                CPU_SAYS_FSGSBASE | CPU_SAYS_SMT,
};
static const struct CpuIdentity ALDER_LAKE = {
    .vendor = CPU_VENDOR_INTEL,
    .family = 6,
    .model = 0x9a,
    .archCapabilities = ARCH_CAPABILITIES_RDCL_NO | ARCH_CAPABILITIES_IBRS_ALL | ARCH_CAPABILITIES_MDS_NO |
                        ARCH_CAPABILITIES_TAA_NO | ARCH_CAPABILITIES_RRSBA | ARCH_CAPABILITIES_RFDS_CLEAR,
    .features = INTEL_CONTROL | CPU_SAYS_RRSBA_CTRL | CPU_SAYS_BHI_CTRL | CPU_SAYS_SMAP | CPU_SAYS_SMT,
};
static const struct CpuIdentity ZEN_4 = {
    .vendor = CPU_VENDOR_AMD,
    .family = 0x19,
    .model = 0x61,
    .stepping = 2,
    .features = AMD_CONTROL | CPU_SAYS_STIBP_ALWAYS_ON | CPU_SAYS_AUTO_IBRS | CPU_SAYS_BTC_NO | CPU_SAYS_IBPB_BRTYPE |
                CPU_SAYS_VERW_CLEAR | CPU_SAYS_SMAP | CPU_SAYS_FSGSBASE | CPU_SAYS_SMT,
};
static const struct CpuIdentity ZEN_2 = {
    .vendor = CPU_VENDOR_AMD,
    .family = 0x17,
    .model = 0x71,
    .features = AMD_CONTROL | CPU_SAYS_IBPB_BRTYPE | CPU_SAYS_SMAP | CPU_SAYS_SMT | CPU_SAYS_TSA_SQ_NO |
                CPU_SAYS_TSA_L1_NO | CPU_SAYS_TSA_FILL_NO,
};

static int refused;

static void countRefused(void *, const char *, va_list) {
    refused++;
}

static void ignore(void *, const char *, va_list) {}

// What cpu gets with line on the command line.
static struct SpeculationDefences with(struct CpuIdentity cpu, const char *line) {
    const struct SettingsReport report = {.error = countRefused, .notice = ignore};
    struct SettingsUnknown unknown;
    refused = 0;
    speculationAsked = (struct SpeculationSettings){};
    settingsApply(line, &speculationSettings, 1, &report, &unknown);
    CHECK_EQUAL(unknown.argumentCount + unknown.environmentCount, (size_t)0);
    struct SpeculationDefences defences = speculationChoose(&cpu, &speculationAsked, false);
    speculationAsked = (struct SpeculationSettings){};
    return defences;
}

static struct CpuIdentity without(struct CpuIdentity cpu, uint64_t features) {
    cpu.features &= ~features;
    return cpu;
}

static struct CpuIdentity saying(struct CpuIdentity cpu, uint64_t features) {
    cpu.features |= features;
    return cpu;
}

TEST(aKabyLakesDefences) {
    struct SpeculationDefences defences = with(KABY_LAKE, "");
    CHECK_EQUAL((int)defences.spectreV2, (int)SPECTRE_V2_IBRS);
    CHECK_EQUAL((int)defences.retbleed, (int)RETBLEED_IBRS);
    CHECK_EQUAL((int)defences.srso, (int)SRSO_NONE);
    CHECK_EQUAL((int)defences.ibpb, (int)USER_BRANCHES_PRCTL);
    CHECK_EQUAL((int)defences.stibp, (int)USER_BRANCHES_PRCTL);
    CHECK_EQUAL((int)defences.storeBypass, (int)STORE_BYPASS_PRCTL);
    CHECK_EQUAL((int)defences.mds, (int)BUFFERS_ON);
    CHECK_EQUAL((int)defences.mmio, (int)BUFFERS_ON);
    CHECK_EQUAL((int)defences.srbds, (int)BUFFERS_ON);
    CHECK_EQUAL((int)defences.gds, (int)BUFFERS_ON);
    CHECK_EQUAL((int)defences.bhi, (int)BHI_OFF);
    CHECK(defences.clearBuffers && defences.clearBuffersIdle && defences.fillReturns);
    CHECK(!defences.its && !defences.returnsOnlyFromStack && !defences.smtOff);
}

// Firmware as old as the CPU: no IBRS, so retpolines, which leave Retbleed open; VERW tried all the same.
TEST(anOldMicrocodesDefences) {
    struct CpuIdentity cpu = without(KABY_LAKE, INTEL_CONTROL | CPU_SAYS_SRBDS_CTRL);
    cpu.archCapabilities = 0;
    struct SpeculationDefences defences = with(cpu, "");
    CHECK_EQUAL((int)defences.spectreV2, (int)SPECTRE_V2_RETPOLINE);
    CHECK_EQUAL((int)defences.retbleed, (int)RETBLEED_NONE);
    CHECK_EQUAL((int)defences.ibpb, (int)USER_BRANCHES_NONE);
    CHECK_EQUAL((int)defences.stibp, (int)USER_BRANCHES_NONE);
    CHECK_EQUAL((int)defences.storeBypass, (int)STORE_BYPASS_NONE);
    CHECK_EQUAL((int)defences.mds, (int)BUFFERS_UCODE_NEEDED);
    CHECK_EQUAL((int)defences.mmio, (int)BUFFERS_UCODE_NEEDED);
    CHECK_EQUAL((int)defences.srbds, (int)BUFFERS_UCODE_NEEDED);
    CHECK_EQUAL((int)defences.gds, (int)BUFFERS_UCODE_NEEDED);
    CHECK(defences.clearBuffers && defences.fillReturns);
    CHECK_EQUAL((int)with(cpu, "gather_data_sampling=force").gds, (int)BUFFERS_FORCED);
}

TEST(callsByPointerFollowTheSpectreV2Defence) {
    CHECK_EQUAL((int)with(ZEN_2, "").indirectForm, (int)INDIRECT_RETPOLINE);
    CHECK_EQUAL((int)with(ZEN_4, "").indirectForm, (int)INDIRECT_PLAIN);
    CHECK_EQUAL((int)with(KABY_LAKE, "").indirectForm, (int)INDIRECT_PLAIN);
    CHECK_EQUAL((int)with(KABY_LAKE, "spectre_v2=retpoline,lfence").indirectForm, (int)INDIRECT_LFENCE);
    CHECK_EQUAL((int)with(ZEN_4, "spectre_v2=eibrs,lfence").indirectForm, (int)INDIRECT_LFENCE);
    CHECK_EQUAL((int)with(ZEN_4, "spectre_v2=eibrs,retpoline").indirectForm, (int)INDIRECT_RETPOLINE);
    CHECK_EQUAL((int)with(ZEN_2, "mitigations=off").indirectForm, (int)INDIRECT_PLAIN);
}

static void checkReturns(struct SpeculationDefences defences, enum ReturnForm form, bool ibpbAtEntry) {
    CHECK_EQUAL((int)defences.returnForm, (int)form);
    CHECK_EQUAL(defences.ibpbAtEntry, ibpbAtEntry);
}

// Linux's srso_apply_mitigation: family 19h's form with the microcode or without.
TEST(zen3And4GetTheirSafeReturn) {
    checkReturns(with(ZEN_4, ""), RETURN_SAFE_ZEN4, false);
    checkReturns(with(without(ZEN_4, CPU_SAYS_IBPB_BRTYPE), ""), RETURN_SAFE_ZEN4, false);
    checkReturns(with(ZEN_4, "spec_rstack_overflow=off"), RETURN_PLAIN, false);
    checkReturns(with(ZEN_4, "spec_rstack_overflow=ibpb"), RETURN_PLAIN, true);
    checkReturns(with(ZEN_4, "spec_rstack_overflow=microcode"), RETURN_PLAIN, false);
    checkReturns(with(ZEN_4, "mitigations=off"), RETURN_PLAIN, false);
    checkReturns(with(saying(ZEN_4, CPU_SAYS_SRSO_USER_KERNEL_NO), ""), RETURN_PLAIN, false);
    checkReturns(with(KABY_LAKE, ""), RETURN_PLAIN, false);
}

// Safe RET with two threads a core, Retbleed's untraining with one; IBPB at entry in place of either.
TEST(zen2sReturnsFollowItsThreadsAndSettings) {
    const struct CpuIdentity oneThread = without(ZEN_2, CPU_SAYS_SMT);
    checkReturns(with(ZEN_2, ""), RETURN_SAFE_ZEN2, false);
    checkReturns(with(oneThread, ""), RETURN_UNTRAINED, false);
    checkReturns(with(ZEN_2, "spec_rstack_overflow=off"), RETURN_UNTRAINED, false);
    checkReturns(with(ZEN_2, "retbleed=off"), RETURN_SAFE_ZEN2, false);
    checkReturns(with(ZEN_2, "mitigations=off"), RETURN_PLAIN, false);
    checkReturns(with(ZEN_2, "retbleed=ibpb"), RETURN_PLAIN, true);
    checkReturns(with(ZEN_2, "spec_rstack_overflow=ibpb"), RETURN_PLAIN, true);
    checkReturns(with(oneThread, "retbleed=ibpb"), RETURN_PLAIN, true);
    // An IBPB that does not reach the returns' guesses leaves SRSO to safe RET: both.
    checkReturns(with(without(ZEN_2, CPU_SAYS_IBPB_BRTYPE), "retbleed=ibpb"), RETURN_SAFE_ZEN2, true);
}

// Linux's init_spectral_chicken: not a defence to turn off.
TEST(zen2sSwitchIsSetOnRealOnesWhateverTheSettings) {
    CHECK(with(ZEN_2, "").zen2BranchesOnlyReal);
    CHECK(with(ZEN_2, "mitigations=off").zen2BranchesOnlyReal);
    CHECK(!with(saying(ZEN_2, CPU_SAYS_HYPERVISOR), "").zen2BranchesOnlyReal);
    CHECK(!with(ZEN_4, "").zen2BranchesOnlyReal);
}

TEST(aZen4sDefences) {
    struct SpeculationDefences defences = with(ZEN_4, "");
    CHECK_EQUAL((int)defences.spectreV2, (int)SPECTRE_V2_EIBRS);
    CHECK_EQUAL((int)defences.srso, (int)SRSO_SAFE_RET);
    CHECK_EQUAL((int)defences.retbleed, (int)RETBLEED_NONE);
    CHECK_EQUAL((int)defences.ibpb, (int)USER_BRANCHES_PRCTL);
    CHECK_EQUAL((int)defences.stibp, (int)USER_BRANCHES_STRICT_PREFERRED);
    CHECK_EQUAL((int)defences.storeBypass, (int)STORE_BYPASS_PRCTL);
    CHECK_EQUAL((int)defences.tsa, (int)BUFFERS_ON);
    CHECK(defences.clearBuffers && defences.clearBuffersIdle);
    CHECK(!defences.fillReturns && !defences.smtOff);
    // Without TSA's microcode VERW clears nothing on AMD, so it is not run.
    defences = with(without(ZEN_4, CPU_SAYS_VERW_CLEAR), "");
    CHECK_EQUAL((int)defences.tsa, (int)BUFFERS_UCODE_NEEDED);
    CHECK(!defences.clearBuffers && !defences.clearBuffersIdle);
    CHECK(!with(without(ZEN_4, CPU_SAYS_SMT), "").clearBuffersIdle);
}

TEST(aZen2sDefences) {
    struct SpeculationDefences defences = with(ZEN_2, "");
    CHECK_EQUAL((int)defences.spectreV2, (int)SPECTRE_V2_RETPOLINE);
    CHECK_EQUAL((int)defences.retbleed, (int)RETBLEED_UNRET);
    CHECK_EQUAL((int)defences.srso, (int)SRSO_SAFE_RET);
    CHECK_EQUAL((int)defences.stibp, (int)USER_BRANCHES_STRICT_PREFERRED);
    CHECK(defences.fillReturns && !defences.clearBuffers);
    defences = with(without(ZEN_2, CPU_SAYS_SMT), "");
    CHECK_EQUAL((int)defences.srso, (int)SRSO_NOSMT);
    CHECK_EQUAL((int)defences.stibp, (int)USER_BRANCHES_NONE);
}

TEST(anAlderLakesDefences) {
    struct SpeculationDefences defences = with(ALDER_LAKE, "");
    CHECK_EQUAL((int)defences.spectreV2, (int)SPECTRE_V2_EIBRS);
    CHECK_EQUAL((int)defences.bhi, (int)BHI_HARDWARE);
    CHECK_EQUAL((int)defences.rfds, (int)BUFFERS_ON);
    CHECK_EQUAL((int)defences.ibpb, (int)USER_BRANCHES_PRCTL);
    CHECK_EQUAL((int)defences.stibp, (int)USER_BRANCHES_NONE);
    CHECK(defences.clearBuffers && !defences.clearBuffersIdle && !defences.fillReturns);
    CHECK_EQUAL((int)with(without(ALDER_LAKE, CPU_SAYS_BHI_CTRL), "").bhi, (int)BHI_LOOP);
    // Retpolines cover BHI once returns come from the return stack alone.
    defences = with(ALDER_LAKE, "spectre_v2=eibrs,retpoline");
    CHECK_EQUAL((int)defences.bhi, (int)BHI_RETPOLINE);
    CHECK(defences.returnsOnlyFromStack);
    defences = with(without(ALDER_LAKE, CPU_SAYS_RRSBA_CTRL), "spectre_v2=eibrs,retpoline");
    CHECK_EQUAL((int)defences.bhi, (int)BHI_HARDWARE);
    CHECK(!defences.returnsOnlyFromStack);
    CHECK_EQUAL((int)with(ALDER_LAKE, "spectre_bhi=off").bhi, (int)BHI_OFF);
    CHECK_EQUAL((int)with(ALDER_LAKE, "spectre_v2=off").bhi, (int)BHI_OFF);
}

static int spectreV2With(struct CpuIdentity cpu, const char *line) {
    return with(cpu, line).spectreV2;
}

TEST(spectreV2FollowsItsSetting) {
    CHECK_EQUAL(spectreV2With(KABY_LAKE, "spectre_v2=off"), (int)SPECTRE_V2_NONE);
    CHECK_EQUAL(spectreV2With(KABY_LAKE, "nospectre_v2 spectre_v2=on"), (int)SPECTRE_V2_NONE);
    CHECK_EQUAL(spectreV2With(KABY_LAKE, "spectre_v2=on"), (int)SPECTRE_V2_RETPOLINE);
    CHECK_EQUAL(spectreV2With(KABY_LAKE, "spectre_v2=retpoline"), (int)SPECTRE_V2_RETPOLINE);
    CHECK_EQUAL(spectreV2With(ZEN_4, "spectre_v2=retpoline,generic"), (int)SPECTRE_V2_RETPOLINE);
    CHECK_EQUAL(spectreV2With(ZEN_4, "spectre_v2=retpoline,lfence"), (int)SPECTRE_V2_LFENCE);
    CHECK_EQUAL(spectreV2With(ZEN_4, "spectre_v2=retpoline,amd"), (int)SPECTRE_V2_LFENCE);
    CHECK_EQUAL(spectreV2With(ZEN_4, "spectre_v2=eibrs,lfence"), (int)SPECTRE_V2_EIBRS_LFENCE);
    CHECK_EQUAL(spectreV2With(ALDER_LAKE, "spectre_v2=ibrs"), (int)SPECTRE_V2_IBRS);
    // What the CPU cannot do is auto.
    CHECK_EQUAL(spectreV2With(KABY_LAKE, "spectre_v2=eibrs"), (int)SPECTRE_V2_IBRS);
    CHECK_EQUAL(spectreV2With(ZEN_4, "spectre_v2=ibrs"), (int)SPECTRE_V2_EIBRS);
    // IBRS at entry is for Retbleed.
    CHECK_EQUAL(spectreV2With(KABY_LAKE, "retbleed=off"), (int)SPECTRE_V2_RETPOLINE);
    CHECK_EQUAL((int)with(KABY_LAKE, "spectre_v2=retpoline").retbleed, (int)RETBLEED_NONE);
}

TEST(retbleedAndSrsoShareIbpb) {
    struct SpeculationDefences defences = with(ZEN_2, "retbleed=ibpb");
    CHECK_EQUAL((int)defences.retbleed, (int)RETBLEED_IBPB);
    CHECK_EQUAL((int)defences.srso, (int)SRSO_IBPB);
    defences = with(ZEN_2, "spec_rstack_overflow=ibpb");
    CHECK_EQUAL((int)defences.retbleed, (int)RETBLEED_IBPB);
    CHECK_EQUAL((int)defences.srso, (int)SRSO_IBPB);
    CHECK_EQUAL((int)with(without(ZEN_2, CPU_SAYS_AMD_IBPB), "retbleed=ibpb").retbleed, (int)RETBLEED_UNRET);
    CHECK(!with(ZEN_2, "retbleed=auto,nosmt").smtOff);
    CHECK(with(without(ZEN_2, CPU_SAYS_AMD_STIBP), "retbleed=auto,nosmt").smtOff);
    CHECK_EQUAL((int)with(ZEN_4, "retbleed=force").retbleed, (int)RETBLEED_UNRET);
}

TEST(srsoFollowsItsSettingAndMicrocode) {
    const struct CpuIdentity old = without(ZEN_4, CPU_SAYS_IBPB_BRTYPE);
    CHECK_EQUAL((int)with(old, "").srso, (int)SRSO_SAFE_RET_UCODE_NEEDED);
    CHECK_EQUAL((int)with(old, "spec_rstack_overflow=ibpb").srso, (int)SRSO_UCODE_NEEDED);
    CHECK_EQUAL((int)with(ZEN_4, "spec_rstack_overflow=off").srso, (int)SRSO_NONE);
    CHECK_EQUAL((int)with(ZEN_4, "spec_rstack_overflow=microcode").srso, (int)SRSO_MICROCODE);
    CHECK_EQUAL((int)with(ZEN_4, "mitigations=auto,no_user_kernel").srso, (int)SRSO_MICROCODE);
    // Zen 5's kernel needs none; between programs an IBPB is enough where predictions are kept apart.
    const struct CpuIdentity zen5 = saying(ZEN_4, CPU_SAYS_SRSO_USER_KERNEL_NO);
    CHECK_EQUAL((int)with(zen5, "").srso, (int)SRSO_MICROCODE);
    CHECK_EQUAL((int)with(saying(zen5, CPU_SAYS_BTB_CTX_ISOLATION), "").srso, (int)SRSO_USER_IBPB);
}

TEST(programsBranchesFollowTheirSetting) {
    struct SpeculationDefences defences = with(KABY_LAKE, "spectre_v2_user=prctl,ibpb");
    CHECK_EQUAL((int)defences.ibpb, (int)USER_BRANCHES_STRICT);
    CHECK_EQUAL((int)defences.stibp, (int)USER_BRANCHES_PRCTL);
    defences = with(KABY_LAKE, "spectre_v2_user=seccomp");
    CHECK_EQUAL((int)defences.ibpb, (int)USER_BRANCHES_SECCOMP);
    CHECK_EQUAL((int)defences.stibp, (int)USER_BRANCHES_SECCOMP);
    CHECK_EQUAL((int)with(ZEN_4, "spectre_v2_user=on").stibp, (int)USER_BRANCHES_STRICT);
    CHECK_EQUAL((int)with(KABY_LAKE, "spectre_v2_user=off").ibpb, (int)USER_BRANCHES_NONE);
    // spectre_v2= wins either way.
    CHECK_EQUAL((int)with(KABY_LAKE, "spectre_v2=on spectre_v2_user=off").ibpb, (int)USER_BRANCHES_STRICT);
    CHECK_EQUAL((int)with(KABY_LAKE, "spectre_v2=off spectre_v2_user=on").ibpb, (int)USER_BRANCHES_NONE);
    defences = with(KABY_LAKE, "mitigations=auto,no_cross_thread");
    CHECK_EQUAL((int)defences.ibpb, (int)USER_BRANCHES_PRCTL);
    CHECK_EQUAL((int)defences.stibp, (int)USER_BRANCHES_NONE);
}

TEST(storeBypassFollowsItsSetting) {
    CHECK_EQUAL((int)with(ZEN_4, "spec_store_bypass_disable=on").storeBypass, (int)STORE_BYPASS_DISABLE);
    CHECK_EQUAL((int)with(ZEN_4, "spec_store_bypass_disable=off").storeBypass, (int)STORE_BYPASS_NONE);
    CHECK_EQUAL((int)with(ZEN_4, "spec_store_bypass_disable=seccomp").storeBypass, (int)STORE_BYPASS_SECCOMP);
    const char *both = "nospec_store_bypass_disable spec_store_bypass_disable=on";
    CHECK_EQUAL((int)with(ZEN_4, both).storeBypass, (int)STORE_BYPASS_NONE);
    // Zen 2 without the bit has LS_CFG's, but a hypervisor may not.
    const struct CpuIdentity old = without(ZEN_2, CPU_SAYS_AMD_SSBD);
    CHECK_EQUAL((int)with(old, "").storeBypass, (int)STORE_BYPASS_PRCTL);
    CHECK_EQUAL((int)with(saying(old, CPU_SAYS_HYPERVISOR), "").storeBypass, (int)STORE_BYPASS_NONE);
}

static void checkWay(struct SpeculationDefences defences, enum StoreBypassWay way, unsigned bit, bool shared) {
    CHECK_EQUAL((int)defences.storeBypassWay, (int)way);
    CHECK_EQUAL((unsigned)defences.lsCfgBit, bit);
    CHECK_EQUAL(defences.lsCfgShared, shared);
}

// Linux's bsp_init_amd for LS_CFG's bits.
TEST(storeBypassIsTurnedOffByTheCpusOwnRegister) {
    checkWay(with(KABY_LAKE, ""), STORE_BYPASS_BY_SPEC_CTRL, 0, false);
    checkWay(with(ZEN_4, ""), STORE_BYPASS_BY_SPEC_CTRL, 0, false);
    checkWay(with(ZEN_4, "spec_store_bypass_disable=off"), STORE_BYPASS_NO_WAY, 0, false);
    struct CpuIdentity old = without(ZEN_2, CPU_SAYS_AMD_SSBD);
    checkWay(with(old, ""), STORE_BYPASS_BY_LS_CFG, 10, true);
    checkWay(with(saying(old, CPU_SAYS_VIRT_SSBD), ""), STORE_BYPASS_BY_VIRT_SPEC_CTRL, 0, false);
    checkWay(with(saying(ZEN_2, CPU_SAYS_VIRT_SSBD), ""), STORE_BYPASS_BY_SPEC_CTRL, 0, false);
    old.family = 0x15;
    checkWay(with(old, ""), STORE_BYPASS_BY_LS_CFG, 54, false);
    old.family = 0x16;
    checkWay(with(old, ""), STORE_BYPASS_BY_LS_CFG, 33, false);
}

// Linux's srso_apply_mitigation: where returns need no guard, a command that leaves them be.
TEST(programsGuessesAreDroppedByTheCheaperCommandWithoutSrso) {
    CHECK_EQUAL((int)with(ZEN_4, "").predictorCommand, PRED_CMD_IBPB);
    CHECK_EQUAL((int)with(saying(ZEN_4, CPU_SAYS_SBPB), "").predictorCommand, PRED_CMD_IBPB);
    CHECK_EQUAL((int)with(saying(ZEN_4, CPU_SAYS_SBPB | CPU_SAYS_SRSO_NO), "").predictorCommand, PRED_CMD_SBPB);
    CHECK_EQUAL((int)with(KABY_LAKE, "").predictorCommand, PRED_CMD_IBPB);
}

// One VERW clears for every flaw, so each must be off for none.
TEST(oneBufferDefenceTurnsOnTheRest) {
    struct SpeculationDefences defences = with(KABY_LAKE, "mds=off");
    CHECK_EQUAL((int)defences.mds, (int)BUFFERS_ON);
    CHECK(defences.clearBuffers);
    defences = with(KABY_LAKE, "mds=full mmio_stale_data=off");
    CHECK_EQUAL((int)defences.mmio, (int)BUFFERS_ON);
    defences = with(KABY_LAKE, "mds=off mmio_stale_data=off");
    CHECK_EQUAL((int)defences.mds, (int)BUFFERS_OFF);
    CHECK_EQUAL((int)defences.mmio, (int)BUFFERS_OFF);
    CHECK(!defences.clearBuffers && !defences.clearBuffersIdle);
    CHECK(!with(ALDER_LAKE, "reg_file_data_sampling=off").clearBuffers);
    CHECK(!with(ZEN_4, "tsa=off").clearBuffers);
    CHECK(with(ZEN_4, "mitigations=off tsa=user").clearBuffers);
}

// Ice Lake's servers: MMIO Stale Data without MDS, cleared before idling only.
TEST(mmioStaleDataAloneIsClearedWhenIdle) {
    struct CpuIdentity cpu = ALDER_LAKE;
    cpu.model = 0x6a;
    cpu.archCapabilities = ARCH_CAPABILITIES_RDCL_NO | ARCH_CAPABILITIES_IBRS_ALL | ARCH_CAPABILITIES_MDS_NO |
                           ARCH_CAPABILITIES_TAA_NO | ARCH_CAPABILITIES_FB_CLEAR;
    struct SpeculationDefences defences = with(cpu, "");
    CHECK_EQUAL((int)defences.mmio, (int)BUFFERS_ON);
    CHECK(!defences.clearBuffers && defences.clearBuffersIdle);
    cpu.archCapabilities |= ARCH_CAPABILITIES_FBSDP_NO;
    CHECK(!with(cpu, "").clearBuffersIdle);
}

// Cascade Lake: free of MDS, so its VERW clears only with the microcode that also brought TSX_CTRL.
TEST(taaNeedsTsxsMicrocode) {
    struct CpuIdentity cpu = saying(ALDER_LAKE, CPU_SAYS_RTM);
    cpu.model = 0x55;
    cpu.stepping = 7;
    cpu.archCapabilities = ARCH_CAPABILITIES_RDCL_NO | ARCH_CAPABILITIES_IBRS_ALL | ARCH_CAPABILITIES_MDS_NO;
    CHECK_EQUAL((int)with(cpu, "").taa, (int)BUFFERS_UCODE_NEEDED);
    cpu.archCapabilities |= ARCH_CAPABILITIES_TSX_CTRL;
    CHECK_EQUAL((int)with(cpu, "").taa, (int)BUFFERS_ON);
    CHECK(with(cpu, "tsx_async_abort=full,nosmt").smtOff);
    CHECK_EQUAL((int)with(without(cpu, CPU_SAYS_RTM), "").taa, (int)BUFFERS_TSX_OFF);
}

TEST(microcodesOwnDefencesFollowTheirSettings) {
    CHECK_EQUAL((int)with(KABY_LAKE, "srbds=off").srbds, (int)BUFFERS_OFF);
    CHECK_EQUAL((int)with(KABY_LAKE, "gather_data_sampling=off").gds, (int)BUFFERS_OFF);
    CHECK_EQUAL((int)with(KABY_LAKE, "gather_data_sampling=force").gds, (int)BUFFERS_ON);
    const struct CpuIdentity guest = saying(KABY_LAKE, CPU_SAYS_HYPERVISOR);
    CHECK_EQUAL((int)with(guest, "").srbds, (int)BUFFERS_HYPERVISOR);
    CHECK_EQUAL((int)with(guest, "").gds, (int)BUFFERS_HYPERVISOR);
    // Kept while only the other thread is defended against, as Linux.
    CHECK_EQUAL((int)with(KABY_LAKE, "mitigations=auto,no_user_kernel,no_user_user").gds, (int)BUFFERS_ON);
    struct CpuIdentity mdsFree = KABY_LAKE;
    mdsFree.archCapabilities = ARCH_CAPABILITIES_MDS_NO | ARCH_CAPABILITIES_FBSDP_NO | ARCH_CAPABILITIES_PSDP_NO |
                               ARCH_CAPABILITIES_SBDR_SSDP_NO;
    CHECK_EQUAL((int)with(mdsFree, "").srbds, (int)BUFFERS_TSX_OFF);
}

static void checkSwitches(struct SpeculationDefences defences, uint64_t set, uint64_t clear) {
    CHECK_EQUAL(defences.microcodeSet, set);
    CHECK_EQUAL(defences.microcodeClear, clear);
}

// Linux's update_srbds_msr and update_gds_msr.
TEST(microcodesSwitchesFollowTheChoice) {
    checkSwitches(with(KABY_LAKE, ""), 0, MCU_OPT_SRBDS_OFF | MCU_OPT_GDS_OFF);
    checkSwitches(with(KABY_LAKE, "srbds=off"), MCU_OPT_SRBDS_OFF, MCU_OPT_GDS_OFF);
    checkSwitches(with(KABY_LAKE, "gather_data_sampling=off"), MCU_OPT_GDS_OFF, MCU_OPT_SRBDS_OFF);
    checkSwitches(with(KABY_LAKE, "mitigations=off"), MCU_OPT_SRBDS_OFF | MCU_OPT_GDS_OFF, 0);
    // Free of MDS and without TSX: SRBDS's only slows RDRAND.
    struct CpuIdentity mdsFree = KABY_LAKE;
    mdsFree.archCapabilities = ARCH_CAPABILITIES_MDS_NO | ARCH_CAPABILITIES_FBSDP_NO | ARCH_CAPABILITIES_PSDP_NO |
                               ARCH_CAPABILITIES_SBDR_SSDP_NO;
    checkSwitches(with(mdsFree, ""), MCU_OPT_SRBDS_OFF, 0);
}

TEST(microcodesSwitchesAreLeftAloneWhereTheCpuLacksThem) {
    struct CpuIdentity old = without(KABY_LAKE, CPU_SAYS_SRBDS_CTRL);
    checkSwitches(with(old, "mitigations=off"), MCU_OPT_GDS_OFF, 0);
    old.archCapabilities = 0;
    checkSwitches(with(old, "mitigations=off"), 0, 0);
    checkSwitches(with(saying(KABY_LAKE, CPU_SAYS_HYPERVISOR), "mitigations=off"), 0, 0);
    checkSwitches(with(ZEN_4, "mitigations=off"), 0, 0);
}

static void checkBranchSwitches(struct SpeculationDefences defences, bool automaticIbrs, uint64_t set) {
    CHECK_EQUAL(defences.automaticIbrs, automaticIbrs);
    CHECK_EQUAL(defences.branchesSet, set);
    CHECK_EQUAL(defences.branchesClear, SPEC_CTRL_DEFENCES & ~set);
}

// Linux's x86_spec_ctrl_base and EFER once spectre_v2_apply_mitigation, bhi_apply_mitigation and update_stibp_strict
// have run.
TEST(branchSwitchesFollowTheChoice) {
    checkBranchSwitches(with(ZEN_4, ""), true, SPEC_CTRL_STIBP);
    checkBranchSwitches(with(ZEN_4, "spectre_v2=eibrs,lfence"), true, SPEC_CTRL_STIBP);
    checkBranchSwitches(with(ZEN_4, "spectre_v2=retpoline"), false, SPEC_CTRL_STIBP);
    checkBranchSwitches(with(ZEN_4, "spectre_v2_user=off"), true, 0);
    checkBranchSwitches(with(without(ZEN_4, CPU_SAYS_SMT), ""), true, 0);
    // Only for the programs that ask, where the CPU does not prefer it always on.
    checkBranchSwitches(with(without(ZEN_4, CPU_SAYS_STIBP_ALWAYS_ON), ""), true, 0);
    checkBranchSwitches(with(ZEN_2, ""), false, SPEC_CTRL_STIBP);
    checkBranchSwitches(with(ZEN_2, "mitigations=off"), false, 0);
    checkBranchSwitches(with(ZEN_4, "spec_store_bypass_disable=on"), true, SPEC_CTRL_STIBP | SPEC_CTRL_SSBD);
    checkBranchSwitches(with(KABY_LAKE, "spectre_v2_user=on"), false, SPEC_CTRL_IBRS | SPEC_CTRL_STIBP);
    checkBranchSwitches(with(ALDER_LAKE, ""), false, SPEC_CTRL_IBRS | SPEC_CTRL_HISTORY_OFF);
    checkBranchSwitches(with(ALDER_LAKE, "spectre_bhi=off"), false, SPEC_CTRL_IBRS);
    checkBranchSwitches(with(without(ALDER_LAKE, CPU_SAYS_BHI_CTRL), ""), false, SPEC_CTRL_IBRS);
    checkBranchSwitches(with(ALDER_LAKE, "spectre_v2=eibrs,retpoline"), false,
                        SPEC_CTRL_IBRS | SPEC_CTRL_RETURNS_FROM_STACK);
    checkBranchSwitches(with(KABY_LAKE, ""), false, SPEC_CTRL_IBRS);
    checkBranchSwitches(with(KABY_LAKE, "spectre_v2=retpoline"), false, 0);
    checkBranchSwitches(with(ALDER_LAKE, "mitigations=off"), false, 0);
}

// Linux's X86_FEATURE_KERNEL_IBRS.
TEST(ibrsAtEntryIsForIntelBeforeEnhancedIbrsOrAsked) {
    CHECK(with(KABY_LAKE, "").ibrsAtEntry);
    CHECK(!with(KABY_LAKE, "spectre_v2=retpoline").ibrsAtEntry);
    CHECK(!with(KABY_LAKE, "mitigations=off").ibrsAtEntry);
    CHECK(!with(without(KABY_LAKE, INTEL_CONTROL), "").ibrsAtEntry);
    CHECK(!with(ALDER_LAKE, "").ibrsAtEntry);
    CHECK(with(ALDER_LAKE, "spectre_v2=ibrs").ibrsAtEntry);
    CHECK(!with(ZEN_4, "").ibrsAtEntry);
    CHECK(!with(ZEN_2, "spectre_v2=ibrs").ibrsAtEntry);
}

TEST(branchSwitchesAreLeftAloneWhereTheCpuLacksThem) {
    struct SpeculationDefences defences = with(without(KABY_LAKE, INTEL_CONTROL), "");
    CHECK_EQUAL(defences.branchesSet | defences.branchesClear, 0u);
    defences = with(without(ZEN_2, AMD_CONTROL), "");
    CHECK_EQUAL(defences.branchesSet | defences.branchesClear, 0u);
    // Any one of AMD's bits for it means the register is there.
    checkBranchSwitches(with(without(ZEN_2, CPU_SAYS_AMD_IBRS | CPU_SAYS_AMD_STIBP), ""), false, 0);
}

TEST(gdsLockedOnByTheFirmwareStaysOn) {
    struct CpuIdentity cpu = KABY_LAKE;
    cpu.microcodeOptions = MCU_OPT_GDS_LOCKED;
    struct SpeculationDefences defences = with(cpu, "gather_data_sampling=off");
    CHECK_EQUAL((int)defences.gds, (int)BUFFERS_LOCKED);
    checkSwitches(defences, 0, MCU_OPT_SRBDS_OFF | MCU_OPT_GDS_OFF);
}

TEST(itsNeedsSpectreV2sDefence) {
    struct CpuIdentity cpu = KABY_LAKE;
    cpu.stepping = 0xc;
    CHECK(with(cpu, "").its);
    CHECK(!with(cpu, "indirect_target_selection=off").its);
    CHECK(!with(cpu, "spectre_v2=off").its);
    CHECK(!with(cpu, "spectre_v2=retpoline,lfence").its);
    CHECK(!with(KABY_LAKE, "indirect_target_selection=on").its);
    CHECK(with(KABY_LAKE, "indirect_target_selection=force").its);
}

TEST(swapgsIsFencedWhereSmapOrIsolationIsNotEnough) {
    const struct SpeculationSettings none = {};
    struct SpeculationDefences defences = speculationChoose(&KABY_LAKE, &none, false);
    CHECK(defences.fenceSwapgsUser && defences.fenceSwapgsKernel);
    defences = speculationChoose(&KABY_LAKE, &none, true);
    CHECK(!defences.fenceSwapgsUser && defences.fenceSwapgsKernel);
    // AMD's swapgs is safe; the way that skips it is not, unless SMAP stops a program's GS.
    defences = speculationChoose(&ZEN_4, &none, false);
    CHECK(!defences.fenceSwapgsUser && defences.fenceSwapgsKernel);
    CHECK(!with(without(ZEN_4, CPU_SAYS_FSGSBASE), "").fenceSwapgsKernel);
    CHECK(with(without(ZEN_4, CPU_SAYS_FSGSBASE | CPU_SAYS_SMAP), "").fenceSwapgsKernel);
    // On a CPU with Meltdown SMAP does not.
    CHECK(with(without(KABY_LAKE, CPU_SAYS_FSGSBASE), "").fenceSwapgsKernel);
    defences = with(KABY_LAKE, "nospectre_v1");
    CHECK(!defences.spectreV1 && !defences.fenceSwapgsUser && !defences.fenceSwapgsKernel);
}

TEST(mitigationsOffTurnsAllOff) {
    const struct CpuIdentity cpus[] = {KABY_LAKE, ALDER_LAKE, ZEN_4, ZEN_2};
    for (size_t index = 0; index < sizeof(cpus) / sizeof(cpus[0]); index++) {
        struct SpeculationDefences defences = with(cpus[index], "mitigations=off");
        // Microcode's own are on until switched off (microcodesSwitchesFollowTheChoice); Zen 2's switch is no
        // setting's.
        const struct SpeculationDefences none = {.flaws = cpuFlaws(&cpus[index]),
                                                 .zen2BranchesOnlyReal = defences.zen2BranchesOnlyReal,
                                                 .branchesClear = SPEC_CTRL_DEFENCES,
                                                 .microcodeSet = defences.microcodeSet};
        CHECK_EQUAL(memcmp(&defences, &none, sizeof(none)), 0);
        CHECK_EQUAL(refused, 0);
    }
}

TEST(mitigationsTakesLinuxsWords) {
    CHECK(with(KABY_LAKE, "mitigations=auto,nosmt").smtOff);
    CHECK(with(KABY_LAKE, "mds=full,nosmt").smtOff);
    CHECK(with(KABY_LAKE, "mmio_stale_data=full,nosmt").smtOff);
    CHECK(!with(ZEN_4, "mitigations=auto,nosmt").smtOff);
    CHECK_EQUAL((int)with(KABY_LAKE, "mitigations=,no_user_user").storeBypass, (int)STORE_BYPASS_NONE);
    (void)with(KABY_LAKE, "mitigations=auto,no_guest_host,no_guest_guest");
    CHECK_EQUAL(refused, 0);
    // A word not known leaves every defence as it was.
    CHECK_EQUAL(spectreV2With(KABY_LAKE, "mitigations=off,nonsense"), (int)SPECTRE_V2_IBRS);
    CHECK_EQUAL(refused, 1);
    CHECK_EQUAL((int)with(ZEN_2, "retbleed=off,stuff").retbleed, (int)RETBLEED_UNRET);
    CHECK_EQUAL(refused, 1);
}

TEST(eachFlawHasLinuxsLine) {
    static struct Collected collected;
    static struct LogConsole console;
    collectFromNow(&kernelLog, &console, &collected);
    const struct SpeculationDefences defences = with(ZEN_4, "");
    speculationLog(&kernelLog, &defences);
    logRemoveConsole(&kernelLog, &console);
    CHECK(strstr(collected.text, "Spectre V2: Mitigation: Enhanced / Automatic IBRS\n") != nullptr);
    CHECK(strstr(collected.text, "Speculative Return Stack Overflow: Mitigation: Safe RET\n") != nullptr);
    CHECK(strstr(collected.text, "Transient Scheduler Attacks: Mitigation: Clear CPU buffers\n") != nullptr);
    CHECK(strstr(collected.text, "MDS") == nullptr);
    CHECK(strstr(collected.text, "RETBleed") == nullptr);
}
