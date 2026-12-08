#include "speculation/speculation.h"

#include "arch/safe_return.h"
#include "arch/sections.h"

RO_AFTER_INIT struct SpeculationDefences speculationDefences;

// Linux's cpu_select_mitigations (Dec 7, 2026's master), its select and update steps in their order, built without KVM
// and call depth tracking: each choice below is the function named after the flaw there.
struct Choice {
    const struct CpuIdentity *cpu;
    const struct SpeculationSettings *asked;
    // spectre_v2= once what this CPU cannot do fell back to auto.
    enum SpectreV2Choice spectreV2;
    struct SpeculationDefences defences;
};

static bool says(const struct Choice *choice, uint64_t features) {
    return (choice->cpu->features & features) != 0;
}

static bool capable(const struct Choice *choice, uint64_t capabilities) {
    return (choice->cpu->archCapabilities & capabilities) != 0;
}

static bool hasFlaw(const struct Choice *choice, enum CpuFlaw flaw) {
    return (choice->defences.flaws & flaw) != 0;
}

static bool isIntel(const struct Choice *choice) {
    return choice->cpu->vendor == CPU_VENDOR_INTEL;
}

static bool isAmdOrHygon(const struct Choice *choice) {
    return choice->cpu->vendor == CPU_VENDOR_AMD || choice->cpu->vendor == CPU_VENDOR_HYGON;
}

// Linux's init_speculation_control: either vendor's bit counts.
static bool hasIbrs(const struct Choice *choice) {
    return says(choice, CPU_SAYS_SPEC_CTRL | CPU_SAYS_AMD_IBRS);
}

static bool hasIbpb(const struct Choice *choice) {
    return says(choice, CPU_SAYS_SPEC_CTRL | CPU_SAYS_AMD_IBPB);
}

static bool hasStibp(const struct Choice *choice) {
    return says(choice, CPU_SAYS_INTEL_STIBP | CPU_SAYS_AMD_STIBP);
}

// Families 0x15 to 0x18 without a bit for it turn it off in LS_CFG; a hypervisor may not pass that register through.
static bool hasStoreBypassDisable(const struct Choice *choice) {
    unsigned family = choice->cpu->family;
    bool byLsCfg = (choice->cpu->vendor == CPU_VENDOR_AMD && family >= 0x15 && family <= 0x17) ||
                   choice->cpu->vendor == CPU_VENDOR_HYGON;
    return says(choice, CPU_SAYS_INTEL_SSBD | CPU_SAYS_AMD_SSBD | CPU_SAYS_VIRT_SSBD) ||
           (byLsCfg && !says(choice, CPU_SAYS_HYPERVISOR));
}

static bool anyAttacker(const struct Choice *choice) {
    return !choice->asked->noUserKernel || !choice->asked->noUserUser;
}

// asked, or for auto whether the attacker it stops is defended against.
static bool wanted(int asked, bool byDefault) {
    return asked == DEFENCE_ASK_AUTO ? byDefault : asked != DEFENCE_ASK_OFF;
}

static bool isEnhanced(enum SpectreV2Defence defence) {
    return defence == SPECTRE_V2_EIBRS || defence == SPECTRE_V2_EIBRS_LFENCE || defence == SPECTRE_V2_EIBRS_RETPOLINE;
}

static bool hasRetpolines(enum SpectreV2Defence defence) {
    return defence == SPECTRE_V2_RETPOLINE || defence == SPECTRE_V2_EIBRS_RETPOLINE;
}

static enum IndirectForm indirectFormFor(enum SpectreV2Defence defence) {
    if (hasRetpolines(defence)) {
        return INDIRECT_RETPOLINE;
    }
    return defence == SPECTRE_V2_LFENCE || defence == SPECTRE_V2_EIBRS_LFENCE ? INDIRECT_LFENCE : INDIRECT_PLAIN;
}

// Linux's retbleed_apply_mitigation, then srso_apply_mitigation, whose form wins. Without SRSO's microcode it may come
// with IBPB at entry.
static enum ReturnForm returnFormFor(const struct SpeculationDefences *defences, unsigned family) {
    if (defences->srso == SRSO_SAFE_RET || defences->srso == SRSO_SAFE_RET_UCODE_NEEDED) {
        return family == 0x19 ? RETURN_SAFE_ZEN4 : RETURN_SAFE_ZEN2;
    }
    return defences->retbleed == RETBLEED_UNRET ? RETURN_UNTRAINED : RETURN_PLAIN;
}

static uint32_t forcedFlaws(const struct SpeculationSettings *asked) {
    bool spectreV2 = asked->spectreV2 == SPECTRE_V2_ASK_ON && asked->noSpectreV2 == 0;
    return (spectreV2 ? CPU_FLAW_SPECTRE_V2 : 0u) | (asked->retbleedForced ? CPU_FLAW_RETBLEED : 0u) |
           (asked->its == DEFENCE_ASK_FORCE ? CPU_FLAW_ITS : 0u);
}

static enum SpectreV2Choice possibleSpectreV2(const struct Choice *choice) {
    enum SpectreV2Choice asked = (enum SpectreV2Choice)choice->asked->spectreV2;
    if (choice->asked->noSpectreV2 != 0 || !hasFlaw(choice, CPU_FLAW_SPECTRE_V2)) {
        return SPECTRE_V2_ASK_OFF;
    }
    bool enhanced = asked == SPECTRE_V2_ASK_EIBRS || asked == SPECTRE_V2_ASK_EIBRS_LFENCE ||
                    asked == SPECTRE_V2_ASK_EIBRS_RETPOLINE;
    if ((enhanced && !cpuHasEnhancedIbrs(choice->cpu)) ||
        (asked == SPECTRE_V2_ASK_IBRS && (!isIntel(choice) || !hasIbrs(choice)))) {
        return SPECTRE_V2_ASK_AUTO;
    }
    return asked;
}

static enum SpectreV2Defence chooseSpectreV2(const struct Choice *choice) {
    switch (choice->spectreV2) {
    case SPECTRE_V2_ASK_OFF:
        return SPECTRE_V2_NONE;
    case SPECTRE_V2_ASK_RETPOLINE:
    case SPECTRE_V2_ASK_RETPOLINE_GENERIC:
        return SPECTRE_V2_RETPOLINE;
    case SPECTRE_V2_ASK_LFENCE:
    case SPECTRE_V2_ASK_LFENCE_AMD:
        return SPECTRE_V2_LFENCE;
    case SPECTRE_V2_ASK_EIBRS:
        return SPECTRE_V2_EIBRS;
    case SPECTRE_V2_ASK_EIBRS_LFENCE:
        return SPECTRE_V2_EIBRS_LFENCE;
    case SPECTRE_V2_ASK_EIBRS_RETPOLINE:
        return SPECTRE_V2_EIBRS_RETPOLINE;
    case SPECTRE_V2_ASK_IBRS:
        return SPECTRE_V2_IBRS;
    case SPECTRE_V2_ASK_AUTO:
        if (choice->asked->noUserKernel) {
            return SPECTRE_V2_NONE;
        }
        break;
    case SPECTRE_V2_ASK_ON:
        break;
    }
    return cpuHasEnhancedIbrs(choice->cpu) ? SPECTRE_V2_EIBRS : SPECTRE_V2_RETPOLINE;
}

static enum RetbleedDefence chooseRetbleed(const struct Choice *choice) {
    int asked = choice->asked->retbleed;
    if (!hasFlaw(choice, CPU_FLAW_RETBLEED) || asked == RETBLEED_ASK_OFF) {
        return RETBLEED_NONE;
    }
    if (asked == RETBLEED_ASK_UNRET) {
        return RETBLEED_UNRET;
    }
    if (asked == RETBLEED_ASK_IBPB && hasIbpb(choice)) {
        return RETBLEED_IBPB;
    }
    if (choice->asked->noUserKernel) {
        return RETBLEED_NONE;
    }
    if (isAmdOrHygon(choice)) {
        return RETBLEED_UNRET;
    }
    if (!isIntel(choice)) {
        return RETBLEED_NONE;
    }
    if (cpuHasEnhancedIbrs(choice->cpu)) {
        return RETBLEED_EIBRS;
    }
    return hasIbrs(choice) ? RETBLEED_IBRS : RETBLEED_NONE;
}

// Where we differ: with safe-ret asked for on a CPU whose kernel needs none (SRSO_USER_KERNEL_NO), Linux turns to its
// guests' defence; here what is left is between programs, as microcode asks for.
static enum SrsoDefence chooseSrso(const struct Choice *choice) {
    int asked = choice->asked->srso;
    if (!hasFlaw(choice, CPU_FLAW_SRSO) || asked == SRSO_ASK_OFF || (asked == SRSO_ASK_AUTO && !anyAttacker(choice))) {
        return SRSO_NONE;
    }
    if (choice->cpu->family < 0x19 && !says(choice, CPU_SAYS_SMT)) {
        return SRSO_NOSMT;
    }
    bool safeReturn = (asked == SRSO_ASK_SAFE_RET || (asked == SRSO_ASK_AUTO && !choice->asked->noUserKernel)) &&
                      !says(choice, CPU_SAYS_SRSO_USER_KERNEL_NO);
    if (!says(choice, CPU_SAYS_IBPB_BRTYPE)) {
        return safeReturn ? SRSO_SAFE_RET_UCODE_NEEDED : SRSO_UCODE_NEEDED;
    }
    if (safeReturn) {
        return SRSO_SAFE_RET;
    }
    return asked == SRSO_ASK_IBPB ? SRSO_IBPB : SRSO_MICROCODE;
}

static void chooseUserBranches(struct Choice *choice) {
    static const struct {
        enum UserBranchesDefence ibpb;
        enum UserBranchesDefence stibp;
    } BY_CHOICE[] = {
        [USER_BRANCHES_ASK_AUTO] = {.ibpb = USER_BRANCHES_PRCTL, .stibp = USER_BRANCHES_PRCTL},
        [USER_BRANCHES_ASK_OFF] = {},
        [USER_BRANCHES_ASK_ON] = {.ibpb = USER_BRANCHES_STRICT, .stibp = USER_BRANCHES_STRICT},
        [USER_BRANCHES_ASK_PRCTL] = {.ibpb = USER_BRANCHES_PRCTL, .stibp = USER_BRANCHES_PRCTL},
        [USER_BRANCHES_ASK_PRCTL_IBPB] = {.ibpb = USER_BRANCHES_STRICT, .stibp = USER_BRANCHES_PRCTL},
        [USER_BRANCHES_ASK_SECCOMP] = {.ibpb = USER_BRANCHES_SECCOMP, .stibp = USER_BRANCHES_SECCOMP},
        [USER_BRANCHES_ASK_SECCOMP_IBPB] = {.ibpb = USER_BRANCHES_STRICT, .stibp = USER_BRANCHES_SECCOMP},
    };
    // spectre_v2= off and on count for programs too.
    int asked = choice->asked->userBranches;
    if (choice->spectreV2 == SPECTRE_V2_ASK_OFF) {
        asked = USER_BRANCHES_ASK_OFF;
    } else if (choice->spectreV2 == SPECTRE_V2_ASK_ON) {
        asked = USER_BRANCHES_ASK_ON;
    } else if (asked == USER_BRANCHES_ASK_AUTO && choice->asked->noUserUser) {
        asked = USER_BRANCHES_ASK_OFF;
    }
    struct SpeculationDefences *defences = &choice->defences;
    defences->ibpb = hasIbpb(choice) ? BY_CHOICE[asked].ibpb : USER_BRANCHES_NONE;
    enum UserBranchesDefence stibp = BY_CHOICE[asked].stibp;
    bool onlyOneCoreThread = asked == USER_BRANCHES_ASK_AUTO && choice->asked->smt == SMT_DEFENCES_OFF;
    // Intel's enhanced IBRS stays on in programs and covers the other thread; AMD's does not.
    bool covered = isEnhanced(defences->spectreV2) && !says(choice, CPU_SAYS_AUTO_IBRS);
    if (stibp == USER_BRANCHES_NONE || onlyOneCoreThread || covered || !hasStibp(choice) ||
        !says(choice, CPU_SAYS_SMT)) {
        return;
    }
    bool untrained = defences->retbleed == RETBLEED_UNRET || defences->retbleed == RETBLEED_IBPB;
    bool preferred = stibp != USER_BRANCHES_STRICT && says(choice, CPU_SAYS_STIBP_ALWAYS_ON);
    defences->stibp = untrained || preferred ? USER_BRANCHES_STRICT_PREFERRED : stibp;
}

// The defences for a trained branch or return, which lean on one another: Linux's order.
static void chooseBranches(struct Choice *choice) {
    struct SpeculationDefences *defences = &choice->defences;
    choice->spectreV2 = possibleSpectreV2(choice);
    defences->spectreV2 = chooseSpectreV2(choice);
    defences->retbleed = chooseRetbleed(choice);
    defences->srso = chooseSrso(choice);
    // IBRS at every entry also stops Retbleed on Intel, which a retpoline's return does not.
    if (choice->spectreV2 == SPECTRE_V2_ASK_AUTO && !isEnhanced(defences->spectreV2) &&
        defences->retbleed != RETBLEED_NONE && hasIbrs(choice) && isIntel(choice)) {
        defences->spectreV2 = SPECTRE_V2_IBRS;
    }
    if (hasFlaw(choice, CPU_FLAW_RETBLEED)) {
        if (defences->srso == SRSO_IBPB) {
            defences->retbleed = RETBLEED_IBPB;
        }
        if (isIntel(choice)) {
            defences->retbleed = defences->spectreV2 == SPECTRE_V2_IBRS ? RETBLEED_IBRS
                                 : isEnhanced(defences->spectreV2)      ? RETBLEED_EIBRS
                                                                        : RETBLEED_NONE;
        }
    }
    bool lfence = defences->spectreV2 == SPECTRE_V2_LFENCE || defences->spectreV2 == SPECTRE_V2_EIBRS_LFENCE;
    defences->its = hasFlaw(choice, CPU_FLAW_ITS) && wanted(choice->asked->its, !choice->asked->noUserKernel) &&
                    defences->spectreV2 != SPECTRE_V2_NONE && !lfence;
    chooseUserBranches(choice);
    if (hasFlaw(choice, CPU_FLAW_SRSO) && defences->retbleed == RETBLEED_IBPB && says(choice, CPU_SAYS_IBPB_BRTYPE)) {
        defences->srso = SRSO_IBPB;
    }
    if (defences->srso == SRSO_MICROCODE && says(choice, CPU_SAYS_SRSO_USER_KERNEL_NO) &&
        says(choice, CPU_SAYS_BTB_CTX_ISOLATION) && defences->ibpb != USER_BRANCHES_NONE) {
        defences->srso = SRSO_USER_IBPB;
    }
}

static enum BhiDefence chooseBhi(const struct Choice *choice) {
    if (!hasFlaw(choice, CPU_FLAW_BHI) || choice->spectreV2 == SPECTRE_V2_ASK_OFF ||
        !wanted(choice->asked->bhi, !choice->asked->noUserKernel)) {
        return BHI_OFF;
    }
    // A return predicted from elsewhere than the return stack would leave a retpoline open.
    bool returnsSafe = !capable(choice, ARCH_CAPABILITIES_RRSBA) || says(choice, CPU_SAYS_RRSBA_CTRL);
    if (hasRetpolines(choice->defences.spectreV2) && returnsSafe) {
        return BHI_RETPOLINE;
    }
    return says(choice, CPU_SAYS_BHI_CTRL) ? BHI_HARDWARE : BHI_LOOP;
}

static enum StoreBypassDefence chooseStoreBypass(const struct Choice *choice) {
    if (!hasFlaw(choice, CPU_FLAW_STORE_BYPASS) || choice->asked->noStoreBypass != 0 ||
        !hasStoreBypassDisable(choice)) {
        return STORE_BYPASS_NONE;
    }
    switch ((enum StoreBypassChoice)choice->asked->storeBypass) {
    case STORE_BYPASS_ASK_AUTO:
        return choice->asked->noUserUser ? STORE_BYPASS_NONE : STORE_BYPASS_PRCTL;
    case STORE_BYPASS_ASK_ON:
        return STORE_BYPASS_DISABLE;
    case STORE_BYPASS_ASK_OFF:
        return STORE_BYPASS_NONE;
    case STORE_BYPASS_ASK_PRCTL:
        return STORE_BYPASS_PRCTL;
    case STORE_BYPASS_ASK_SECCOMP:
        return STORE_BYPASS_SECCOMP;
    }
    return STORE_BYPASS_NONE;
}

// The order of Linux's __speculation_ctrl_update, and bsp_init_amd's bits of LS_CFG.
static void chooseStoreBypassWay(struct Choice *choice) {
    struct SpeculationDefences *defences = &choice->defences;
    if (defences->storeBypass == STORE_BYPASS_NONE) {
        return;
    }
    if (says(choice, CPU_SAYS_AMD_SSBD)) {
        defences->storeBypassWay = STORE_BYPASS_BY_SPEC_CTRL;
    } else if (says(choice, CPU_SAYS_VIRT_SSBD)) {
        defences->storeBypassWay = STORE_BYPASS_BY_VIRT_SPEC_CTRL;
    } else if (says(choice, CPU_SAYS_INTEL_SSBD)) {
        defences->storeBypassWay = STORE_BYPASS_BY_SPEC_CTRL;
    } else {
        unsigned family = choice->cpu->family;
        defences->storeBypassWay = STORE_BYPASS_BY_LS_CFG;
        defences->lsCfgBit = family == 0x15 ? 54 : family == 0x16 ? 33 : 10;
        defences->lsCfgShared = family >= 0x17;
    }
}

static enum BufferDefence withMicrocode(bool on, bool microcode) {
    if (!on) {
        return BUFFERS_OFF;
    }
    return microcode ? BUFFERS_ON : BUFFERS_UCODE_NEEDED;
}

// VERW clears for all four of Intel's at once, so one turned on turns on every one the CPU has. MMIO Stale Data alone
// needs none at the way to user mode, only before idling, as it reaches only memory a guest or driver maps.
static void chooseBuffers(struct Choice *choice) {
    const struct SpeculationSettings *asked = choice->asked;
    struct SpeculationDefences *defences = &choice->defences;
    bool any = anyAttacker(choice);
    bool hasMds = hasFlaw(choice, CPU_FLAW_MDS);
    bool hasTaa = hasFlaw(choice, CPU_FLAW_TAA) && says(choice, CPU_SAYS_RTM);
    bool hasMmio = hasFlaw(choice, CPU_FLAW_MMIO_STALE_DATA);
    bool hasRfds = hasFlaw(choice, CPU_FLAW_RFDS);
    bool mdsOn = hasMds && wanted(asked->mds, any);
    bool taaOn = hasTaa && wanted(asked->taa, any);
    bool mmioOn = hasMmio && wanted(asked->mmio, any);
    bool rfdsOn = hasRfds && wanted(asked->rfds, any);
    bool rfdsCleared = capable(choice, ARCH_CAPABILITIES_RFDS_CLEAR);
    bool clear = mdsOn || taaOn || (mmioOn && (hasMds || hasTaa)) || (rfdsOn && rfdsCleared);

    bool mdClear = says(choice, CPU_SAYS_MD_CLEAR);
    bool mdsNo = capable(choice, ARCH_CAPABILITIES_MDS_NO);
    bool fillClear =
        capable(choice, ARCH_CAPABILITIES_FB_CLEAR) || (mdClear && says(choice, CPU_SAYS_FLUSH_L1D) && !mdsNo);
    mmioOn = mmioOn || (hasMmio && clear);
    defences->mds = withMicrocode(hasMds && clear, mdClear);
    defences->taa = withMicrocode(hasTaa && clear, mdClear && (!mdsNo || capable(choice, ARCH_CAPABILITIES_TSX_CTRL)));
    if (hasFlaw(choice, CPU_FLAW_TAA) && !hasTaa) {
        defences->taa = BUFFERS_TSX_OFF;
    }
    defences->mmio = withMicrocode(mmioOn, fillClear);
    defences->rfds = withMicrocode(rfdsOn || (hasRfds && clear), rfdsCleared);
    defences->tsa =
        withMicrocode(hasFlaw(choice, CPU_FLAW_TSA) && wanted(asked->tsa, any), says(choice, CPU_SAYS_VERW_CLEAR));

    bool tsaOn = defences->tsa == BUFFERS_ON;
    bool smt = says(choice, CPU_SAYS_SMT);
    // Without its microcode VERW is still tried on Intel: a hypervisor may hide that the host has it.
    defences->clearBuffers = clear || tsaOn;
    defences->clearBuffersIdle = (mmioOn && !capable(choice, ARCH_CAPABILITIES_FBSDP_NO)) || (tsaOn && smt) ||
                                 (defences->mds != BUFFERS_OFF && hasFlaw(choice, CPU_FLAW_MSBDS_ONLY) && smt);
}

static enum BufferDefence chooseSrbds(const struct Choice *choice) {
    if (!hasFlaw(choice, CPU_FLAW_SRBDS) || !anyAttacker(choice)) {
        return BUFFERS_OFF;
    }
    if (capable(choice, ARCH_CAPABILITIES_MDS_NO) && !says(choice, CPU_SAYS_RTM) &&
        !hasFlaw(choice, CPU_FLAW_MMIO_STALE_DATA)) {
        return BUFFERS_TSX_OFF;
    }
    if (says(choice, CPU_SAYS_HYPERVISOR)) {
        return BUFFERS_HYPERVISOR;
    }
    if (!says(choice, CPU_SAYS_SRBDS_CTRL)) {
        return BUFFERS_UCODE_NEEDED;
    }
    return choice->asked->srbds == DEFENCE_ASK_OFF ? BUFFERS_OFF : BUFFERS_ON;
}

static enum BufferDefence chooseGds(const struct Choice *choice) {
    if (!hasFlaw(choice, CPU_FLAW_GDS)) {
        return BUFFERS_OFF;
    }
    if (says(choice, CPU_SAYS_HYPERVISOR)) {
        return BUFFERS_HYPERVISOR;
    }
    if (!capable(choice, ARCH_CAPABILITIES_GDS_CTRL)) {
        return choice->asked->gds == DEFENCE_ASK_FORCE ? BUFFERS_FORCED : BUFFERS_UCODE_NEEDED;
    }
    if ((choice->cpu->microcodeOptions & MCU_OPT_GDS_LOCKED) != 0) {
        return BUFFERS_LOCKED;
    }
    bool byDefault = anyAttacker(choice) || choice->asked->smt != SMT_DEFENCES_OFF;
    return wanted(choice->asked->gds, byDefault) ? BUFFERS_ON : BUFFERS_OFF;
}

// Linux's update_srbds_msr and update_gds_msr. SRBDS's is turned off where TSX being off already protects, as it makes
// RDRAND slow. GDS's is cleared even when locked: another core may not be.
static void chooseMicrocodeSwitches(struct Choice *choice) {
    struct SpeculationDefences *defences = &choice->defences;
    if (says(choice, CPU_SAYS_HYPERVISOR)) {
        return;
    }
    if (hasFlaw(choice, CPU_FLAW_SRBDS) && says(choice, CPU_SAYS_SRBDS_CTRL)) {
        *(defences->srbds == BUFFERS_ON ? &defences->microcodeClear : &defences->microcodeSet) |= MCU_OPT_SRBDS_OFF;
    }
    if (hasFlaw(choice, CPU_FLAW_GDS) && capable(choice, ARCH_CAPABILITIES_GDS_CTRL)) {
        *(defences->gds == BUFFERS_OFF ? &defences->microcodeSet : &defences->microcodeClear) |= MCU_OPT_GDS_OFF;
    }
}

// With isolation the write of CR3 already stops the CPU running ahead past swapgs. SMAP stops a guess through a user
// GS only on a CPU without Meltdown, and not once a program may put a kernel address there (FSGSBASE).
static void chooseSpectreV1(struct Choice *choice, bool isolated) {
    struct SpeculationDefences *defences = &choice->defences;
    defences->spectreV1 =
        hasFlaw(choice, CPU_FLAW_SPECTRE_V1) && choice->asked->noSpectreV1 == 0 && !choice->asked->noUserKernel;
    bool smapStops = says(choice, CPU_SAYS_SMAP) && !hasFlaw(choice, CPU_FLAW_MELTDOWN);
    defences->fenceSwapgsKernel = defences->spectreV1 && (says(choice, CPU_SAYS_FSGSBASE) || !smapStops);
    defences->fenceSwapgsUser = defences->fenceSwapgsKernel && hasFlaw(choice, CPU_FLAW_SWAPGS) && !isolated;
}

static bool wantsSmtOff(const struct Choice *choice) {
    const struct SpeculationSettings *asked = choice->asked;
    const struct SpeculationDefences *defences = &choice->defences;
    bool full = asked->smt == SMT_DEFENCES_ON;
    bool mds = defences->mds != BUFFERS_OFF && !hasFlaw(choice, CPU_FLAW_MSBDS_ONLY) &&
               (full || asked->mds == DEFENCE_ASK_FULL_NOSMT);
    bool taa = (defences->taa == BUFFERS_ON || defences->taa == BUFFERS_UCODE_NEEDED) &&
               (full || asked->taa == DEFENCE_ASK_FULL_NOSMT);
    bool mmio = defences->mmio != BUFFERS_OFF && (full || asked->mmio == DEFENCE_ASK_FULL_NOSMT);
    bool untrained = defences->retbleed == RETBLEED_UNRET || defences->retbleed == RETBLEED_IBPB;
    bool retbleed = untrained && !hasStibp(choice) && (full || asked->retbleedNoSmt);
    bool l1tf = hasFlaw(choice, CPU_FLAW_L1TF) && full && !asked->noUserKernel;
    return mds || taa || mmio || retbleed || l1tf;
}

// What Linux's spectre_v2_apply_mitigation, bhi_apply_mitigation and update_stibp_strict leave on for good. The rest of
// its bits are cleared: the firmware or a kernel before may have left them. With IBRS at entry its bit is the kernel's
// too, off only in user mode.
static void chooseBranchSwitches(struct Choice *choice) {
    struct SpeculationDefences *defences = &choice->defences;
    bool ibrs = defences->spectreV2 == SPECTRE_V2_EIBRS || defences->spectreV2 == SPECTRE_V2_EIBRS_LFENCE ||
                defences->spectreV2 == SPECTRE_V2_EIBRS_RETPOLINE;
    defences->automaticIbrs = ibrs && says(choice, CPU_SAYS_AUTO_IBRS);
    defences->ibrsAtEntry = defences->spectreV2 == SPECTRE_V2_IBRS;
    bool stibp = defences->stibp == USER_BRANCHES_STRICT || defences->stibp == USER_BRANCHES_STRICT_PREFERRED;
    if (!says(choice, CPU_SAYS_SPEC_CTRL | CPU_SAYS_INTEL_STIBP | CPU_SAYS_INTEL_SSBD | CPU_SAYS_AMD_IBRS |
                          CPU_SAYS_AMD_STIBP | CPU_SAYS_AMD_SSBD)) {
        return;
    }
    bool noStoreBypass =
        defences->storeBypass == STORE_BYPASS_DISABLE && defences->storeBypassWay == STORE_BYPASS_BY_SPEC_CTRL;
    defences->branchesSet = ((ibrs && !defences->automaticIbrs) || defences->ibrsAtEntry ? SPEC_CTRL_IBRS : 0) |
                            (stibp ? SPEC_CTRL_STIBP : 0) | (noStoreBypass ? SPEC_CTRL_SSBD : 0) |
                            (defences->returnsOnlyFromStack ? SPEC_CTRL_RETURNS_FROM_STACK : 0) |
                            (defences->bhi == BHI_HARDWARE ? SPEC_CTRL_HISTORY_OFF : 0);
    defences->branchesClear = SPEC_CTRL_DEFENCES & ~defences->branchesSet;
}

struct SpeculationDefences speculationChoose(const struct CpuIdentity *cpu, const struct SpeculationSettings *settings,
                                             bool isolated) {
    struct Choice choice = {
        .cpu = cpu, .asked = settings, .defences = {.flaws = cpuFlaws(cpu) | forcedFlaws(settings)}};
    struct SpeculationDefences *defences = &choice.defences;
    chooseSpectreV1(&choice, isolated);
    chooseBranches(&choice);
    chooseBuffers(&choice);
    defences->bhi = chooseBhi(&choice);
    defences->storeBypass = chooseStoreBypass(&choice);
    chooseStoreBypassWay(&choice);
    defences->srbds = chooseSrbds(&choice);
    defences->gds = chooseGds(&choice);
    chooseMicrocodeSwitches(&choice);
    enum SpectreV2Defence spectreV2 = defences->spectreV2;
    defences->fillReturns =
        spectreV2 == SPECTRE_V2_RETPOLINE || spectreV2 == SPECTRE_V2_LFENCE || spectreV2 == SPECTRE_V2_IBRS;
    defences->returnsOnlyFromStack = (hasRetpolines(spectreV2) || spectreV2 == SPECTRE_V2_EIBRS_LFENCE) &&
                                     capable(&choice, ARCH_CAPABILITIES_RRSBA) && says(&choice, CPU_SAYS_RRSBA_CTRL);
    defences->indirectForm = indirectFormFor(spectreV2);
    defences->returnForm = returnFormFor(defences, cpu->family);
    defences->ibpbAtEntry = defences->retbleed == RETBLEED_IBPB || defences->srso == SRSO_IBPB;
    if (defences->ibpb != USER_BRANCHES_NONE) {
        bool returnsSafe = defences->srso == SRSO_NONE && says(&choice, CPU_SAYS_SBPB);
        defences->predictorCommand = returnsSafe ? PRED_CMD_SBPB : PRED_CMD_IBPB;
    }
    // Linux's init_spectral_chicken, whatever the settings say.
    defences->zen2BranchesOnlyReal = cpuIsZen2(cpu) && !says(&choice, CPU_SAYS_HYPERVISOR);
    chooseBranchSwitches(&choice);
    defences->smtOff = wantsSmtOff(&choice);
    return choice.defences;
}
