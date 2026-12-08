// Which defence this boot takes against each speculation flaw (docs/architecture/speculation.md), as Linux's
// cpu_select_mitigations with its settings. A pure choice: init/speculation.c turns on those built so far.
#pragma once

#include "arch/cpu_flaws.h"
#include "arch/retpoline.h"
#include "arch/returns.h"
#include "log/log.h"
#include "settings/settings.h"

#include <stdint.h>

// What the command line asks for; all zero is Linux's default. An int each, as SETTING_CHOICE writes one.
enum SpectreV2Choice {
    SPECTRE_V2_ASK_AUTO,
    SPECTRE_V2_ASK_OFF,
    SPECTRE_V2_ASK_ON,
    SPECTRE_V2_ASK_RETPOLINE,
    SPECTRE_V2_ASK_RETPOLINE_GENERIC,
    SPECTRE_V2_ASK_LFENCE,
    SPECTRE_V2_ASK_LFENCE_AMD,
    SPECTRE_V2_ASK_EIBRS,
    SPECTRE_V2_ASK_EIBRS_LFENCE,
    SPECTRE_V2_ASK_EIBRS_RETPOLINE,
    SPECTRE_V2_ASK_IBRS,
};
enum UserBranchesChoice {
    USER_BRANCHES_ASK_AUTO,
    USER_BRANCHES_ASK_OFF,
    USER_BRANCHES_ASK_ON,
    USER_BRANCHES_ASK_PRCTL,
    USER_BRANCHES_ASK_PRCTL_IBPB,
    USER_BRANCHES_ASK_SECCOMP,
    USER_BRANCHES_ASK_SECCOMP_IBPB,
};
enum RetbleedChoice { RETBLEED_ASK_AUTO, RETBLEED_ASK_OFF, RETBLEED_ASK_UNRET, RETBLEED_ASK_IBPB };
enum SrsoChoice { SRSO_ASK_AUTO, SRSO_ASK_OFF, SRSO_ASK_MICROCODE, SRSO_ASK_SAFE_RET, SRSO_ASK_IBPB };
enum StoreBypassChoice {
    STORE_BYPASS_ASK_AUTO,
    STORE_BYPASS_ASK_ON,
    STORE_BYPASS_ASK_OFF,
    STORE_BYPASS_ASK_PRCTL,
    STORE_BYPASS_ASK_SECCOMP,
};
// The flaws with one defence. The last word is each setting's own: "full,nosmt", or "force".
enum DefenceChoice {
    DEFENCE_ASK_AUTO,
    DEFENCE_ASK_OFF,
    DEFENCE_ASK_ON,
    DEFENCE_ASK_FULL_NOSMT,
    DEFENCE_ASK_FORCE = DEFENCE_ASK_FULL_NOSMT,
};
enum SmtChoice { SMT_DEFENCES_AUTO, SMT_DEFENCES_OFF, SMT_DEFENCES_ON };

struct SpeculationSettings {
    // mitigations=: whom not to defend against, and defences between a core's two threads.
    bool noUserKernel;
    bool noUserUser;
    int smt;
    int noSpectreV1;
    int noSpectreV2;
    int spectreV2;
    int userBranches;
    int retbleed;
    bool retbleedNoSmt;
    bool retbleedForced;
    int srso;
    int noStoreBypass;
    int storeBypass;
    int mds;
    int taa;
    int mmio;
    int rfds;
    int srbds;
    int gds;
    int its;
    int bhi;
    int tsa;
};

enum SpectreV2Defence : uint8_t {
    SPECTRE_V2_NONE,
    SPECTRE_V2_RETPOLINE,
    SPECTRE_V2_LFENCE,
    SPECTRE_V2_EIBRS,
    SPECTRE_V2_EIBRS_LFENCE,
    SPECTRE_V2_EIBRS_RETPOLINE,
    SPECTRE_V2_IBRS,
};
// How a program's branches are kept from another's: IBPB at a switch, STIBP between a core's threads.
enum UserBranchesDefence : uint8_t {
    USER_BRANCHES_NONE,
    USER_BRANCHES_STRICT,
    USER_BRANCHES_STRICT_PREFERRED,
    USER_BRANCHES_PRCTL,
    USER_BRANCHES_SECCOMP,
};
enum RetbleedDefence : uint8_t { RETBLEED_NONE, RETBLEED_UNRET, RETBLEED_IBPB, RETBLEED_IBRS, RETBLEED_EIBRS };
enum SrsoDefence : uint8_t {
    SRSO_NONE,
    SRSO_UCODE_NEEDED,
    SRSO_SAFE_RET_UCODE_NEEDED,
    SRSO_MICROCODE,
    SRSO_NOSMT,
    SRSO_SAFE_RET,
    SRSO_IBPB,
    SRSO_USER_IBPB,
};
enum StoreBypassDefence : uint8_t { STORE_BYPASS_NONE, STORE_BYPASS_DISABLE, STORE_BYPASS_PRCTL, STORE_BYPASS_SECCOMP };
// Which register turns it off.
enum StoreBypassWay : uint8_t {
    STORE_BYPASS_NO_WAY,
    STORE_BYPASS_BY_SPEC_CTRL,
    STORE_BYPASS_BY_VIRT_SPEC_CTRL,
    STORE_BYPASS_BY_LS_CFG,
};
// The buffers' VERW, and the defences microcode makes itself. FORCED is GDS's: AVX off, as there is no microcode;
// LOCKED too: on, and the firmware lets nobody turn it off.
enum BufferDefence : uint8_t {
    BUFFERS_OFF,
    BUFFERS_ON,
    BUFFERS_UCODE_NEEDED,
    BUFFERS_TSX_OFF,
    BUFFERS_HYPERVISOR,
    BUFFERS_FORCED,
    BUFFERS_LOCKED,
};
// BHI_RETPOLINE: the retpolines already cover it.
enum BhiDefence : uint8_t { BHI_OFF, BHI_RETPOLINE, BHI_HARDWARE, BHI_LOOP };

struct SpeculationDefences {
    uint32_t flaws;
    bool spectreV1;
    enum SpectreV2Defence spectreV2;
    enum UserBranchesDefence ibpb;
    enum UserBranchesDefence stibp;
    enum RetbleedDefence retbleed;
    enum SrsoDefence srso;
    enum StoreBypassDefence storeBypass;
    // NO_WAY where the defence is NONE; LS_CFG's bit, and whether a core's two threads share it (Zen 1 and 2).
    enum StoreBypassWay storeBypassWay;
    uint8_t lsCfgBit;
    bool lsCfgShared;
    enum BufferDefence mds;
    enum BufferDefence taa;
    enum BufferDefence mmio;
    enum BufferDefence rfds;
    enum BufferDefence srbds;
    enum BufferDefence gds;
    enum BufferDefence tsa;
    enum BhiDefence bhi;
    bool its;
    // What the entry, the exit, the switch and idling do for them: LFENCE after a swapgs and where one is skipped, VERW
    // before user mode and before idling, the return predictor filled at a thread switch, its other sources off.
    bool fenceSwapgsUser;
    bool fenceSwapgsKernel;
    bool clearBuffers;
    bool clearBuffersIdle;
    bool fillReturns;
    bool returnsOnlyFromStack;
    // What the kernel's calls and jumps by pointer become, and its returns; every branch guess dropped at each entry.
    enum IndirectForm indirectForm;
    enum ReturnForm returnForm;
    bool ibpbAtEntry;
    // What a switch between programs writes to PRED_CMD (arch/safe_return.h), Linux's x86_pred_cmd; 0 where none does.
    uint8_t predictorCommand;
    // Zen 2's switch for guessing no branches where there are none (arch/cpu_flaws.h).
    bool zen2BranchesOnlyReal;
    // EFER's Automatic IBRS; IBRS set at each entry and cleared at each exit; IA32_SPEC_CTRL's bits each core sets and
    // clears as it starts, both 0 where the CPU lacks it.
    bool automaticIbrs;
    bool ibrsAtEntry;
    uint64_t branchesSet;
    uint64_t branchesClear;
    // IA32_MCU_OPT_CTRL's switches each core sets and clears; both 0 where it is left alone, or the CPU lacks it.
    uint64_t microcodeSet;
    uint64_t microcodeClear;
    // A setting asks for one thread a core.
    bool smtOff;
};

// cpu's features already corrected (cpuFeaturesCorrected); isolated: page-table isolation is on.
struct SpeculationDefences speculationChoose(const struct CpuIdentity *cpu, const struct SpeculationSettings *settings,
                                             bool isolated);

// Linux's words for each flaw the CPU has, as its /sys/devices/system/cpu/vulnerabilities shows them.
void speculationLog(struct Log *log, const struct SpeculationDefences *defences);

// This boot's, set once by init/speculation.c.
extern struct SpeculationDefences speculationDefences;
extern struct SpeculationSettings speculationAsked;
extern const struct SettingsTable speculationSettings;
