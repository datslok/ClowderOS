#include "speculation/speculation.h"

#include <stddef.h>

// Linux's words (bugs.c's *_strings).
static const char *const SPECTRE_V2_WORDS[] = {
    [SPECTRE_V2_NONE] = "Vulnerable",
    [SPECTRE_V2_RETPOLINE] = "Mitigation: Retpolines",
    [SPECTRE_V2_LFENCE] = "Vulnerable: LFENCE",
    [SPECTRE_V2_EIBRS] = "Mitigation: Enhanced / Automatic IBRS",
    [SPECTRE_V2_EIBRS_LFENCE] = "Mitigation: Enhanced / Automatic IBRS + LFENCE",
    [SPECTRE_V2_EIBRS_RETPOLINE] = "Mitigation: Enhanced / Automatic IBRS + Retpolines",
    [SPECTRE_V2_IBRS] = "Mitigation: IBRS",
};

static const char *const RETBLEED_WORDS[] = {
    [RETBLEED_NONE] = "Vulnerable",
    [RETBLEED_UNRET] = "Mitigation: untrained return thunk",
    [RETBLEED_IBPB] = "Mitigation: IBPB",
    [RETBLEED_IBRS] = "Mitigation: IBRS",
    [RETBLEED_EIBRS] = "Mitigation: Enhanced IBRS",
};

static const char *const SRSO_WORDS[] = {
    [SRSO_NONE] = "Vulnerable",
    [SRSO_UCODE_NEEDED] = "Vulnerable: No microcode",
    [SRSO_SAFE_RET_UCODE_NEEDED] = "Vulnerable: Safe RET, no microcode",
    [SRSO_MICROCODE] = "Vulnerable: Microcode, no safe RET",
    [SRSO_NOSMT] = "Mitigation: SMT disabled",
    [SRSO_SAFE_RET] = "Mitigation: Safe RET",
    [SRSO_IBPB] = "Mitigation: IBPB",
    [SRSO_USER_IBPB] = "Mitigation: IBPB on context switch",
};

static const char *const STORE_BYPASS_WORDS[] = {
    [STORE_BYPASS_NONE] = "Vulnerable",
    [STORE_BYPASS_DISABLE] = "Mitigation: Speculative Store Bypass disabled",
    [STORE_BYPASS_PRCTL] = "Mitigation: Speculative Store Bypass disabled via prctl",
    [STORE_BYPASS_SECCOMP] = "Mitigation: Speculative Store Bypass disabled via prctl and seccomp",
};

// MDS, TAA and MMIO Stale Data, whose VERW is tried without its microcode.
static const char *const VERW_WORDS[] = {
    [BUFFERS_OFF] = "Vulnerable",
    [BUFFERS_ON] = "Mitigation: Clear CPU buffers",
    [BUFFERS_UCODE_NEEDED] = "Vulnerable: Clear CPU buffers attempted, no microcode",
    [BUFFERS_TSX_OFF] = "Mitigation: TSX disabled",
};

static const char *const RFDS_WORDS[] = {
    [BUFFERS_OFF] = "Vulnerable",
    [BUFFERS_ON] = "Mitigation: Clear Register File",
    [BUFFERS_UCODE_NEEDED] = "Vulnerable: No microcode",
};

static const char *const TSA_WORDS[] = {
    [BUFFERS_OFF] = "Vulnerable",
    [BUFFERS_ON] = "Mitigation: Clear CPU buffers",
    [BUFFERS_UCODE_NEEDED] = "Vulnerable: No microcode",
};

static const char *const MICROCODE_WORDS[] = {
    [BUFFERS_OFF] = "Vulnerable",
    [BUFFERS_ON] = "Mitigation: Microcode",
    [BUFFERS_UCODE_NEEDED] = "Vulnerable: No microcode",
    [BUFFERS_TSX_OFF] = "Mitigation: TSX disabled",
    [BUFFERS_HYPERVISOR] = "Unknown: Dependent on hypervisor status",
    [BUFFERS_FORCED] = "Mitigation: AVX disabled, no microcode",
    [BUFFERS_LOCKED] = "Mitigation: Microcode (locked)",
};

// From Linux's spectre_bhi_state.
static const char *const BHI_WORDS[] = {
    [BHI_OFF] = "Vulnerable",
    [BHI_RETPOLINE] = "Retpoline",
    [BHI_HARDWARE] = "BHI_DIS_S",
    [BHI_LOOP] = "SW loop",
};

// Meltdown has its own lines (mm/pti.h), and L1TF needs no choice: every entry not present is already inverted.
void speculationLog(struct Log *log, const struct SpeculationDefences *defences) {
    const struct {
        uint32_t flaw;
        const char *name;
        const char *words;
    } lines[] = {
        {.flaw = CPU_FLAW_SPECTRE_V1,
         .name = "Spectre V1",
         .words = defences->spectreV1
                      ? "Mitigation: usercopy/swapgs barriers and __user pointer sanitization"
                      : "Vulnerable: __user pointer sanitization and usercopy barriers only; no swapgs barriers"},
        {.flaw = CPU_FLAW_SPECTRE_V2, .name = "Spectre V2", .words = SPECTRE_V2_WORDS[defences->spectreV2]},
        {.flaw = CPU_FLAW_BHI, .name = "Spectre BHI", .words = BHI_WORDS[defences->bhi]},
        {.flaw = CPU_FLAW_RETBLEED, .name = "RETBleed", .words = RETBLEED_WORDS[defences->retbleed]},
        {.flaw = CPU_FLAW_ITS,
         .name = "ITS",
         .words = defences->its ? "Mitigation: Aligned branch/return thunks" : "Vulnerable"},
        {.flaw = CPU_FLAW_SRSO, .name = "Speculative Return Stack Overflow", .words = SRSO_WORDS[defences->srso]},
        {.flaw = CPU_FLAW_STORE_BYPASS,
         .name = "Speculative Store Bypass",
         .words = STORE_BYPASS_WORDS[defences->storeBypass]},
        {.flaw = CPU_FLAW_MDS, .name = "MDS", .words = VERW_WORDS[defences->mds]},
        {.flaw = CPU_FLAW_TAA, .name = "TAA", .words = VERW_WORDS[defences->taa]},
        {.flaw = CPU_FLAW_MMIO_STALE_DATA, .name = "MMIO Stale Data", .words = VERW_WORDS[defences->mmio]},
        {.flaw = CPU_FLAW_RFDS, .name = "Register File Data Sampling", .words = RFDS_WORDS[defences->rfds]},
        {.flaw = CPU_FLAW_SRBDS, .name = "SRBDS", .words = MICROCODE_WORDS[defences->srbds]},
        {.flaw = CPU_FLAW_GDS, .name = "GDS", .words = MICROCODE_WORDS[defences->gds]},
        {.flaw = CPU_FLAW_TSA, .name = "Transient Scheduler Attacks", .words = TSA_WORDS[defences->tsa]},
    };
    for (size_t index = 0; index < sizeof(lines) / sizeof(lines[0]); index++) {
        if ((defences->flaws & lines[index].flaw) != 0) {
            logWriteTo(log, LOG_INFO, "%s: %s", lines[index].name, lines[index].words);
        }
    }
}
