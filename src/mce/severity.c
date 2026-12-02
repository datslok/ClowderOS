// How bad a machine check is: Linux's arch/x86/kernel/cpu/mce/severity.c, its rules and messages, its order.
#include "mce/mce.h"

// Linux's mc_recoverable: RIP both restartable and the culprit.
static bool recoverableIp(uint64_t mcgStatus) {
    uint64_t both = MCG_STATUS_RIPV | MCG_STATUS_EIPV;
    return (mcgStatus & both) == both;
}

enum MceContext mceErrorContext(const struct MceRecord *record, bool recoverable) {
    if ((record->cs & 3) == 3) {
        return MCE_IN_USER;
    }
    if (!recoverableIp(record->mcgStatus) || !recoverable) {
        return MCE_IN_KERNEL;
    }
    return MCE_IN_KERNEL_RECOV;
}

// AMD's (Linux's mce_severity_amd): AR, action required, unless a rule below says otherwise.
static enum MceSeverity severityAmd(const struct MceCore *core, const struct MceRecord *record, enum MceContext context,
                                    const char **message) {
    uint64_t status = record->status;
    const char *panicMessage = nullptr;
    enum MceSeverity severity = MCE_AR_SEVERITY;
    if ((status & MCI_STATUS_PCC) != 0) {
        panicMessage = "Processor Context Corrupt";
        severity = MCE_PANIC_SEVERITY;
    } else if ((status & MCI_STATUS_DEFERRED) != 0) {
        severity = MCE_DEFERRED_SEVERITY;
    } else if ((status & MCI_STATUS_UC) == 0) {
        severity = MCE_KEEP_SEVERITY;
    } else if ((status & MCI_STATUS_OVER) != 0 && !core->cpu.overflowRecovery) {
        panicMessage = "Overflowed uncorrected error without MCA Overflow Recovery";
        severity = MCE_PANIC_SEVERITY;
    } else if (!core->cpu.succor) {
        panicMessage = "Uncorrected error without MCA Recovery";
        severity = MCE_PANIC_SEVERITY;
    } else if (context == MCE_IN_KERNEL) {
        panicMessage = "Uncorrected unrecoverable error in kernel context";
        severity = MCE_PANIC_SEVERITY;
    }
    if (message != nullptr && panicMessage != nullptr) {
        *message = panicMessage;
    }
    return severity;
}

// Linux's struct severity: a rule matches when every condition it sets holds.
enum RuleSer : uint8_t { ANY_SER, SER_REQUIRED, NO_SER };
enum RuleException : uint8_t { ANY_EXCEPTION, IN_EXCEPTION, NOT_IN_EXCEPTION };

struct Rule {
    uint64_t mask;
    uint64_t result;
    uint64_t mcgMask;
    uint64_t mcgResult;
    enum RuleSer ser;
    // 0: any.
    enum MceContext context;
    enum RuleException exception;
    // Intel's family 6 model, 0 for any; the least stepping; the banks, bankLow 0 for any.
    unsigned model;
    unsigned stepping;
    unsigned bankLow;
    unsigned bankHigh;
    enum MceSeverity severity;
    const char *message;
};

static constexpr uint64_t UC_S = MCI_STATUS_UC | MCI_STATUS_S;
static constexpr uint64_t UC_AR = MCI_STATUS_UC | MCI_STATUS_AR;
static constexpr uint64_t UC_SAR = MCI_STATUS_UC | MCI_STATUS_S | MCI_STATUS_AR;
static constexpr uint64_t ADDR_MISC = MCI_STATUS_ADDRV | MCI_STATUS_MISCV;
static constexpr uint64_t AR_ADDR = MCI_STATUS_OVER | UC_SAR | ADDR_MISC | MCACOD;
static constexpr unsigned INTEL_SKYLAKE_X = 0x55;

// Linux's severities[], with its CONFIG_MEMORY_FAILURE rules, so that taking a page off when processes come changes no
// grade. Where we differ: Linux's two rules for SEAM non-root mode (MCG_STATUS bit 12, inside a TDX guest) are left
// out, as this kernel is no TDX host and the bit is never set; such an error takes the kernel's rules below them.
static const struct Rule RULES[] = {
    {.mask = MCI_STATUS_VAL, .result = 0, .severity = MCE_NO_SEVERITY, .message = "Invalid"},
    {.mask = MCI_STATUS_EN,
     .result = 0,
     .exception = IN_EXCEPTION,
     .severity = MCE_NO_SEVERITY,
     .message = "Not enabled"},
    {.mask = MCI_STATUS_PCC,
     .result = MCI_STATUS_PCC,
     .severity = MCE_PANIC_SEVERITY,
     .message = "Processor context corrupt"},
    {.mcgMask = MCG_STATUS_MCIP,
     .mcgResult = 0,
     .exception = IN_EXCEPTION,
     .severity = MCE_PANIC_SEVERITY,
     .message = "MCIP not set in MCA handler"},
    {.mcgMask = MCG_STATUS_RIPV | MCG_STATUS_EIPV,
     .mcgResult = 0,
     .exception = IN_EXCEPTION,
     .severity = MCE_PANIC_SEVERITY,
     .message = "Neither restart nor error IP"},
    {.mcgMask = MCG_STATUS_RIPV,
     .mcgResult = 0,
     .exception = IN_EXCEPTION,
     .context = MCE_IN_KERNEL,
     .severity = MCE_PANIC_SEVERITY,
     .message = "In kernel and no restart IP"},
    {.mcgMask = MCG_STATUS_RIPV,
     .mcgResult = 0,
     .exception = IN_EXCEPTION,
     .context = MCE_IN_KERNEL_RECOV,
     .severity = MCE_PANIC_SEVERITY,
     .message = "In kernel and no restart IP"},
    {.mask = MCI_STATUS_UC, .result = 0, .ser = NO_SER, .severity = MCE_KEEP_SEVERITY, .message = "Corrected error"},
    {.mask = UC_AR | MCACOD_SCRUBMSK,
     .result = MCI_STATUS_UC | MCACOD_SCRUB,
     .ser = SER_REQUIRED,
     .severity = MCE_AO_SEVERITY,
     .message = "Action optional: memory scrubbing error"},
    {.mask = UC_AR | MCACOD,
     .result = MCI_STATUS_UC | MCACOD_L3WB,
     .ser = SER_REQUIRED,
     .severity = MCE_AO_SEVERITY,
     .message = "Action optional: last level cache writeback error"},
    // Skylake-X and Cascade Lake's patrol scrubber reports uncorrected errors with this signature through CMCI.
    {.mask = MCI_STATUS_UC | ADDR_MISC | 0xffffeff0,
     .result = ADDR_MISC | 0x001000c0,
     .ser = SER_REQUIRED,
     .model = INTEL_SKYLAKE_X,
     .stepping = 4,
     .bankLow = 13,
     .bankHigh = 18,
     .severity = MCE_AO_SEVERITY,
     .message = "Uncorrected Patrol Scrub Error"},
    {.mask = UC_SAR,
     .result = MCI_STATUS_UC,
     .ser = SER_REQUIRED,
     .severity = MCE_UCNA_SEVERITY,
     .message = "Uncorrected no action required"},
    {.mask = MCI_STATUS_OVER | UC_SAR,
     .result = MCI_STATUS_UC | MCI_STATUS_AR,
     .ser = SER_REQUIRED,
     .severity = MCE_PANIC_SEVERITY,
     .message = "Illegal combination (UCNA with AR=1)"},
    {.mask = MCI_STATUS_S,
     .result = 0,
     .ser = SER_REQUIRED,
     .severity = MCE_KEEP_SEVERITY,
     .message = "Non signaled machine check"},
    {.mask = MCI_STATUS_OVER | UC_SAR,
     .result = MCI_STATUS_OVER | UC_SAR,
     .ser = SER_REQUIRED,
     .severity = MCE_PANIC_SEVERITY,
     .message = "Action required with lost events"},
    {.mask = MCI_STATUS_OVER | UC_SAR | ADDR_MISC,
     .result = UC_SAR | ADDR_MISC,
     .mcgMask = MCG_STATUS_RIPV | MCG_STATUS_EIPV,
     .mcgResult = MCG_STATUS_RIPV,
     .ser = SER_REQUIRED,
     .severity = MCE_KEEP_SEVERITY,
     .message = "Action required but unaffected thread is continuable"},
    {.mask = AR_ADDR,
     .result = UC_SAR | ADDR_MISC | MCACOD_DATA,
     .ser = SER_REQUIRED,
     .context = MCE_IN_KERNEL_RECOV,
     .severity = MCE_AR_SEVERITY,
     .message = "Action required: data load in error recoverable area of kernel"},
    {.mask = AR_ADDR,
     .result = UC_SAR | ADDR_MISC | MCACOD_DATA,
     .ser = SER_REQUIRED,
     .context = MCE_IN_USER,
     .severity = MCE_AR_SEVERITY,
     .message = "Action required: data load error in a user process"},
    {.mask = AR_ADDR,
     .result = UC_SAR | ADDR_MISC | MCACOD_INSTR,
     .ser = SER_REQUIRED,
     .context = MCE_IN_USER,
     .severity = MCE_AR_SEVERITY,
     .message = "Action required: instruction fetch error in a user process"},
    {.mask = AR_ADDR,
     .result = UC_SAR | ADDR_MISC | MCACOD_DATA,
     .ser = SER_REQUIRED,
     .context = MCE_IN_KERNEL,
     .severity = MCE_PANIC_SEVERITY,
     .message = "Data load in unrecoverable area of kernel"},
    {.mask = AR_ADDR,
     .result = UC_SAR | ADDR_MISC | MCACOD_INSTR,
     .ser = SER_REQUIRED,
     .context = MCE_IN_KERNEL,
     .severity = MCE_PANIC_SEVERITY,
     .message = "Instruction fetch error in kernel"},
    {.mask = MCI_STATUS_OVER | UC_SAR,
     .result = UC_SAR,
     .ser = SER_REQUIRED,
     .severity = MCE_PANIC_SEVERITY,
     .message = "Action required: unknown MCACOD"},
    {.mask = MCI_STATUS_OVER | UC_SAR,
     .result = UC_S,
     .ser = SER_REQUIRED,
     .severity = MCE_SOME_SEVERITY,
     .message = "Action optional: unknown MCACOD"},
    {.mask = MCI_STATUS_OVER | UC_SAR,
     .result = MCI_STATUS_OVER | UC_S,
     .ser = SER_REQUIRED,
     .severity = MCE_SOME_SEVERITY,
     .message = "Action optional with lost events"},
    {.mask = MCI_STATUS_OVER | MCI_STATUS_UC,
     .result = MCI_STATUS_OVER | MCI_STATUS_UC,
     .severity = MCE_PANIC_SEVERITY,
     .message = "Overflowed uncorrected"},
    {.mask = MCI_STATUS_UC,
     .result = MCI_STATUS_UC,
     .context = MCE_IN_KERNEL,
     .severity = MCE_PANIC_SEVERITY,
     .message = "Uncorrected in kernel"},
    {.mask = MCI_STATUS_UC, .result = MCI_STATUS_UC, .severity = MCE_UC_SEVERITY, .message = "Uncorrected"},
    // Matches everything: keep it last.
    {.severity = MCE_SOME_SEVERITY, .message = "No match"},
};

static bool ruleMatches(const struct Rule *rule, const struct MceCore *core, const struct MceRecord *record,
                        enum MceContext context, bool exception) {
    const struct MceCpu *cpu = &core->cpu;
    if ((record->status & rule->mask) != rule->result || (record->mcgStatus & rule->mcgMask) != rule->mcgResult) {
        return false;
    }
    if ((rule->ser == SER_REQUIRED && !core->ser) || (rule->ser == NO_SER && core->ser)) {
        return false;
    }
    if (rule->context != 0 && rule->context != context) {
        return false;
    }
    if (rule->exception != ANY_EXCEPTION && (rule->exception == IN_EXCEPTION) != exception) {
        return false;
    }
    bool sameCpu = cpu->vendor == MCE_VENDOR_INTEL && cpu->family == 6 && cpu->model == rule->model;
    if (rule->model != 0 && (!sameCpu || cpu->stepping < rule->stepping)) {
        return false;
    }
    return rule->bankLow == 0 || (record->bank >= rule->bankLow && record->bank <= rule->bankHigh);
}

enum MceSeverity mceSeverity(const struct MceCore *core, const struct MceRecord *record, enum MceContext context,
                             bool exception, const char **message) {
    if (core->cpu.vendor == MCE_VENDOR_AMD) {
        return severityAmd(core, record, context, message);
    }
    const struct Rule *rule = RULES;
    while (!ruleMatches(rule, core, record, context, exception)) {
        rule++;
    }
    if (message != nullptr) {
        *message = rule->message;
    }
    return rule->severity;
}
