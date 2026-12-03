#define LOG_PREFIX "mce: "
#include "mce/mce.h"

#include <limits.h>

#include "mce/internal.h"

#include "arch/gdt.h"
#include "lib/bitmap.h"
#include "lib/errno.h"
#include "lib/format.h"
#include "lib/value.h"

// Linux's HW_ERR, before every line of a record, which tools parse.
#define HW_ERR "[Hardware Error]: "

struct MceConfig mceConfig = MCE_CONFIG_DEFAULT;

// Linux's mcheck_enable, one word each mce=. A bare mce turns on the 32-bit Pentium's machine checks: nothing on
// x86-64. Where we differ: Linux passes a word it does not know to init after "mce argument %s ignored. Please use
// /sys"; here it is refused as any setting's bad value is.
static int setOption(void *variable, const char *value, size_t length) {
    struct MceConfig *config = variable;
    if (value == nullptr) {
        return 0;
    }
    struct {
        const char *word;
        bool *flag;
    } const flags[] = {
        {"no_cmci", &config->cmciDisabled},  {"no_lmce", &config->lmceDisabled},
        {"dont_log_ce", &config->dontLogCe}, {"print_all", &config->printAll},
        {"ignore_ce", &config->ignoreCe},    {"bios_cmci_threshold", &config->biosCmciThreshold},
        {"recovery", &config->recovery},
    };
    for (size_t index = 0; index < sizeof(flags) / sizeof(flags[0]); index++) {
        if (valueIs(value, length, flags[index].word)) {
            *flags[index].flag = true;
            return 0;
        }
    }
    if (valueIs(value, length, "off")) {
        config->disabled = 1;
    } else if (valueIs(value, length, "bootlog") || valueIs(value, length, "nobootlog")) {
        config->bootlog = value[0] == 'b';
    } else if (length > 0 && value[0] >= '0' && value[0] <= '9') {
        int64_t timeout_us;
        if (valueParseSigned(value, length, &timeout_us) != 0 || timeout_us > INT_MAX) {
            return -EINVAL;
        }
        config->monarchTimeout_us = (int)timeout_us;
    } else {
        return -EINVAL;
    }
    return 0;
}

static const struct Setting MCE_SETTINGS[] = {
    {.name = "mce", .type = SETTING_HANDLER, .variable = &mceConfig, .handler = setOption},
    {.name = "nomce", .type = SETTING_PRESET, .variable = &mceConfig.disabled, .preset = 1},
    {.name = "mce.check_interval",
     .type = SETTING_INTEGER,
     .variable = &mceConfig.checkInterval_s,
     .minimum = 0,
     .maximum = INT_MAX},
};
const struct SettingsTable mceSettings = SETTINGS_TABLE(MCE_SETTINGS);

// Linux's __mcheck_cpu_cap_init: the banks counted, at most 64, each to be written all ones and polled.
static void countBanks(struct MceCore *core) {
    uint64_t cap = readMsr(core, MSR_MCG_CAP);
    unsigned count = cap & MCG_CAP_COUNT;
    if (count > MCE_BANKS_MOST) {
        logWriteTo(core->log, LOG_WARNING, LOG_PREFIX "Using only %u machine check banks out of %u", MCE_BANKS_MOST,
                   count);
        count = MCE_BANKS_MOST;
    }
    core->bankCount = count;
    core->ser = (cap & MCG_CAP_SER) != 0;
    for (unsigned bank = 0; bank < count; bank++) {
        core->banks[bank] = (struct MceBank){.ctl = ~0ull, .init = true};
    }
    core->pollBanks = allBanks(core);
    if ((cap & MCG_CAP_CTL_PRESENT) != 0) {
        writeMsr(core, MSR_MCG_CTL, ~0ull);
    }
}

// Linux's amd_apply_global_quirks and intel_apply_global_quirks: no bootlog on AMD before family 0x11, nor on Intel
// before the Core Yonah (family 6 model 0xe), whose banks may hold junk after a reset.
static bool bootlogWanted(const struct MceCore *core) {
    if (core->config->bootlog >= 0) {
        return core->config->bootlog != 0;
    }
    const struct MceCpu *cpu = &core->cpu;
    if (cpu->vendor == MCE_VENDOR_AMD) {
        return cpu->family >= 0x11;
    }
    if (cpu->vendor == MCE_VENDOR_INTEL) {
        return intelFromYonah(cpu);
    }
    return true;
}

// Linux's smca_configure, its interrupt bits set once the APIC runs (amd_threshold.c): McaX set, so uncorrected errors
// are the OS's.
static void configureSmca(struct MceCore *core, unsigned bank) {
    uint32_t msr = bankRegister(core, bank, MCE_CONFIG);
    uint64_t config = readMsr(core, msr);
    core->banks[bank].lsbInStatus = (config & MCA_CONFIG_LSB_IN_STATUS) != 0;
    core->banks[bank].paddrv = (config & MCA_CONFIG_PADDRV) != 0;
    writeMsr(core, msr, config | MCA_CONFIG_MCAX);
}

// Linux's __mcheck_cpu_init_vendor, so far: Intel's P6 family before Nehalem (model 0x1a), whose bank 0 CTL is
// reserved (SDM 18.3.2.1; FreeBSD's mca.c, Linux's older intel quirk: bank 0 not initialised); AMD's K8 GART erratum,
// bank 4's bit 10 (amd_apply_cpu_quirks; its K7 bank 0 quirk is for a 32-bit CPU); SMCA. The interrupts come once
// the APIC runs (mceStartInterrupts).
static void startVendor(struct MceCore *core) {
    if (core->cpu.vendor == MCE_VENDOR_INTEL && core->cpu.family == 6 && core->cpu.model < 0x1a &&
        core->bankCount > 0) {
        core->banks[0].init = false;
    }
    if (core->cpu.vendor != MCE_VENDOR_AMD) {
        return;
    }
    if (core->cpu.family == 0xf && core->bankCount > 4) {
        core->banks[4].ctl &= ~(1ull << 10);
    }
    for (unsigned bank = 0; core->cpu.smca && bank < core->bankCount; bank++) {
        configureSmca(core, bank);
    }
}

// Linux's __mcheck_cpu_init_prepare_banks after the bootlog: each bank enabled and cleared, there if CTL reads back.
static void prepareBanks(struct MceCore *core) {
    for (unsigned bank = 0; bank < core->bankCount; bank++) {
        struct MceBank *entry = &core->banks[bank];
        if (!entry->init) {
            continue;
        }
        writeMsr(core, bankRegister(core, bank, MCE_CTL), entry->ctl);
        writeMsr(core, bankRegister(core, bank, MCE_STATUS), 0);
        entry->init = readMsr(core, bankRegister(core, bank, MCE_CTL)) != 0;
    }
}

// Ours, Linux says nothing here: the banks, how many interrupt (no poll needed), how the rest are polled.
static void logStarted(const struct MceCore *core) {
    char line[LOG_LINE_MAX];
    size_t length = formatText(line, sizeof(line), LOG_PREFIX "CPU %u: %u banks%s", core->cpu.cpu, core->bankCount,
                               core->cpu.smca ? " (SMCA)" : "");
    unsigned byInterrupt = (unsigned)__builtin_popcountll(allBanks(core) & ~core->pollBanks);
    unsigned polled = core->bankCount - byInterrupt;
    if (byInterrupt > 0) {
        length += formatText(line + length, sizeof(line) - length, ", %u by interrupt", byInterrupt);
    }
    if (polled > 0 && (core->config->ignoreCe || core->config->checkInterval_s == 0)) {
        formatText(line + length, sizeof(line) - length, ", not polled");
    } else if (polled > 0 && byInterrupt > 0) {
        formatText(line + length, sizeof(line) - length, ", %u polled every %d s", polled,
                   core->config->checkInterval_s);
    } else if (polled > 0) {
        formatText(line + length, sizeof(line) - length, ", polled every %d s", core->config->checkInterval_s);
    }
    logWriteTo(core->log, LOG_INFO, "%s", line);
}

bool mceStartCore(struct MceCore *core) {
    if (core->config->disabled != 0 || !core->cpu.available) {
        return false;
    }
    countBanks(core);
    core->bootlog = bootlogWanted(core);
    core->mcelogHint = (struct RateLimit)RATE_LIMIT_DEFAULT;
    core->poolFull = (struct RateLimit)RATE_LIMIT_DEFAULT;
    core->interval_ns = (uint64_t)core->config->checkInterval_s * 1'000'000'000;
    startVendor(core);
    if (core->bootlog) {
        mcePollBanks(core, MCE_POLL_UC | MCE_POLL_QUEUE_LOG, allBanks(core));
    }
    prepareBanks(core);
    core->ops->enable(core->context);
    return true;
}

void mceStartInterrupts(struct MceCore *core) {
    cmciStart(core, readMsr(core, MSR_MCG_CAP));
    amdInterruptsStart(core);
    logStarted(core);
}

// Linux's ser_should_log_poll_error: an error not enabled, or an uncorrected one needing no action (UCNA: no PCC, no
// S), is the poll's; one with S is the #MC's.
static bool serShouldLog(uint64_t status) {
    if ((status & MCI_STATUS_EN) == 0) {
        return true;
    }
    return (status & (MCI_STATUS_PCC | MCI_STATUS_S)) == 0;
}

// Linux's should_log_poll_error and smca_should_log_poll_error: on SMCA, a valid STATUS, else a deferred error in
// DESTAT, which becomes the record's status.
static bool shouldLog(struct MceCore *core, unsigned flags, struct MceRecord *record) {
    if (core->cpu.smca) {
        if ((record->status & MCI_STATUS_VAL) != 0) {
            return true;
        }
        record->status = readMsr(core, bankRegister(core, record->bank, MCE_DESTAT));
        uint64_t wanted = MCI_STATUS_VAL | MCI_STATUS_DEFERRED;
        record->deferredRegisters = (record->status & wanted) == wanted;
        return record->deferredRegisters;
    }
    if ((record->status & MCI_STATUS_VAL) == 0) {
        return false;
    }
    if ((flags & MCE_POLL_UC) != 0 || (record->status & MCI_STATUS_UC) == 0) {
        return true;
    }
    return core->ser && serShouldLog(record->status);
}

// Bits high down to low of value, Linux's GENMASK_ULL(high, low) applied.
static uint64_t keepBits(uint64_t value, unsigned high, unsigned low) {
    uint64_t mask = (~0ull >> (63 - high)) & (~0ull << low);
    return value & mask;
}

// Linux's mce_read_aux and smca_extract_err_addr.
static void readAux(struct MceCore *core, struct MceRecord *record) {
    unsigned bank = record->bank;
    if ((record->status & MCI_STATUS_MISCV) != 0) {
        record->misc = readMsr(core, bankRegister(core, bank, MCE_MISC));
    }
    if ((record->status & MCI_STATUS_ADDRV) != 0) {
        enum MceRegister reg = record->deferredRegisters ? MCE_DEADDR : MCE_ADDR;
        record->addr = readMsr(core, bankRegister(core, bank, reg));
        // The address's bits below MISC's lowest valid bit mean nothing.
        if (core->ser && (record->status & MCI_STATUS_MISCV) != 0) {
            unsigned shift = record->misc & 0x3f;
            record->addr = record->addr >> shift << shift;
        }
        if (core->cpu.smca && core->banks[bank].lsbInStatus) {
            record->addr = keepBits(record->addr, 56, record->status >> 24 & 0x3f);
        } else if (core->cpu.smca) {
            record->addr = keepBits(record->addr, 55, record->addr >> 56 & 0x3f);
        }
    }
    if (core->cpu.smca) {
        record->ipid = readMsr(core, bankRegister(core, bank, MCE_IPID));
        if ((record->status & MCI_STATUS_SYNDV) != 0) {
            record->synd = readMsr(core, bankRegister(core, bank, MCE_SYND));
            record->synd1 = readMsr(core, bankRegister(core, bank, MCE_SYND1));
            record->synd2 = readMsr(core, bankRegister(core, bank, MCE_SYND2));
        }
    }
}

// Linux's mce_usable_address: whether the error names memory a page can be taken off for. Intel's: MISC valid, a
// physical address at most a page fine. AMD's: on older CPUs bank 4's DRAM ECC (extended code 8); then SMCA's PADDRV
// where the bank has it, else poison.
static bool usableAddress(const struct MceCore *core, const struct MceRecord *record) {
    uint64_t status = record->status;
    if ((status & MCI_STATUS_ADDRV) == 0) {
        return false;
    }
    if (core->cpu.vendor == MCE_VENDOR_INTEL) {
        unsigned lsb = record->misc & 0x3f;
        unsigned mode = record->misc >> 6 & 7;
        return (status & MCI_STATUS_MISCV) != 0 && lsb <= 12 && mode == 2;
    }
    if (core->cpu.vendor != MCE_VENDOR_AMD) {
        return true;
    }
    if (!core->cpu.smca && record->bank == 4) {
        return (status >> 16 & 0x1f) == 8;
    }
    if (core->cpu.smca && core->banks[record->bank].paddrv) {
        return (status & MCI_STATUS_PADDRV) != 0;
    }
    return (status & MCI_STATUS_POISON) != 0;
}

// Linux's clear_bank and amd_clear_bank: AMD's counters set to interrupt again; an SMCA deferred error's DESTAT
// cleared; STATUS too, unless the error was read from DESTAT.
static void clearBank(struct MceCore *core, const struct MceRecord *record) {
    if (core->cpu.vendor == MCE_VENDOR_AMD) {
        amdRearmBank(core, record->bank);
    }
    if (core->cpu.smca && (record->status & MCI_STATUS_DEFERRED) != 0) {
        writeMsr(core, bankRegister(core, record->bank, MCE_DESTAT), 0);
    }
    if (record->deferredRegisters) {
        return;
    }
    writeMsr(core, bankRegister(core, record->bank, MCE_STATUS), 0);
}

// Linux's RIP line: " !INEXACT!" when RIP is not the culprit (no EIPV); the symbol, as %pS, in the kernel's code.
static void printIp(const struct MceCore *core, struct Log *log, const struct MceRecord *record) {
    const char *inexact = (record->mcgStatus & MCG_STATUS_EIPV) == 0 ? " !INEXACT!" : "";
    const struct Symbol *symbol = nullptr;
    if (record->cs == SELECTOR_KERNEL_CODE && core->symbols != nullptr) {
        symbol = symbolsFind(core->symbols, record->ip);
    }
    if (symbol == nullptr) {
        logWriteTo(log, LOG_EMERG, LOG_PREFIX HW_ERR "RIP%s %02x:<%016llx> ", inexact, (unsigned)record->cs,
                   (unsigned long long)record->ip);
        return;
    }
    logWriteTo(log, LOG_EMERG, LOG_PREFIX HW_ERR "RIP%s %02x:<%016llx> {%s+0x%llx/0x%llx}", inexact,
               (unsigned)record->cs, (unsigned long long)record->ip, symbolsName(core->symbols, symbol),
               (unsigned long long)(record->ip - symbol->address), (unsigned long long)symbol->size);
}

// Linux's __print_mce and print_mce: the lines tools parse. Every record, as nothing yet claims one (Linux's
// mce_default_notifier prints those no consumer handled, all of them with mce=print_all).
static void printRecord(struct MceCore *core, struct Log *log, const struct MceRecord *record) {
    const struct MceCpu *cpu = &core->cpu;
    const char *exception = (record->mcgStatus & MCG_STATUS_MCIP) != 0 ? " Exception" : "";
    logWriteTo(log, LOG_EMERG, LOG_PREFIX HW_ERR "CPU %u: Machine Check%s: %llx Bank %u: %016llx", cpu->cpu, exception,
               (unsigned long long)record->mcgStatus, record->bank, (unsigned long long)record->status);
    if (record->ip != 0) {
        printIp(core, log, record);
    }
    char line[LOG_LINE_MAX];
    size_t length = formatText(line, sizeof(line), "TSC %llx ", (unsigned long long)record->tsc);
    const struct {
        const char *name;
        uint64_t value;
        bool smcaOnly;
    } fields[] = {
        {"ADDR", record->addr, false},  {"MISC", record->misc, false},  {"SYND", record->synd, true},
        {"SYND1", record->synd1, true}, {"SYND2", record->synd2, true}, {"IPID", record->ipid, true},
    };
    for (size_t index = 0; index < sizeof(fields) / sizeof(fields[0]) && length < sizeof(line); index++) {
        if (fields[index].value != 0 && (!fields[index].smcaOnly || cpu->smca)) {
            length += formatText(line + length, sizeof(line) - length, "%s %llx ", fields[index].name,
                                 (unsigned long long)fields[index].value);
        }
    }
    logWriteTo(log, LOG_EMERG, LOG_PREFIX HW_ERR "%s", line);
    // TIME is 0 until a real-time clock is read, SOCKET 0 until the topology is (the SMP step).
    logWriteTo(log, LOG_EMERG, LOG_PREFIX HW_ERR "PROCESSOR %u:%x TIME %llu SOCKET %u APIC %x microcode %x",
               (unsigned)cpu->vendor, (unsigned)cpu->signature, 0ull, 0u, (unsigned)cpu->apicId,
               (unsigned)cpu->microcode);
    if (cpu->vendor != MCE_VENDOR_AMD) {
        logWriteLimitedTo(log, &core->mcelogHint, now(core), "print_mce", LOG_EMERG,
                          LOG_PREFIX HW_ERR "Run the above through 'mcelog --ascii'");
    }
}

// Linux's mce_log, a line a record, then its notifiers printing the record; queued (the bootlog's MCP_QUEUE_LOG),
// the record alone.
static void logRecord(struct MceCore *core, const struct MceRecord *record, bool queued) {
    core->logged++;
    if (!queued) {
        logWriteTo(core->log, LOG_INFO, LOG_PREFIX HW_ERR "Machine check events logged");
    }
    printRecord(core, core->log, record);
}

unsigned mcePollBanks(struct MceCore *core, unsigned flags, uint64_t banks) {
    uint64_t mcgStatus = readMsr(core, MSR_MCG_STATUS);
    uint64_t tsc = (flags & MCE_POLL_TIMESTAMP) != 0 ? core->ops->readTsc(core->context) : 0;
    unsigned count = 0;
    for (unsigned bank = 0; bank < core->bankCount; bank++) {
        if (core->banks[bank].ctl == 0 || (banks >> bank & 1) == 0) {
            continue;
        }
        struct MceRecord record = {
            .bank = bank,
            .mcgStatus = mcgStatus,
            .status = readMsr(core, bankRegister(core, bank, MCE_STATUS)),
            .tsc = tsc,
        };
        // Every bank read counts, an empty one towards ending a storm, as Linux's.
        if (!core->config->cmciDisabled) {
            stormTrack(core, bank, record.status);
        }
        if (!shouldLog(core, flags, &record)) {
            continue;
        }
        readAux(core, &record);
        if (!core->config->dontLogCe || usableAddress(core, &record)) {
            logRecord(core, &record, (flags & MCE_POLL_QUEUE_LOG) != 0);
            count++;
        }
        clearBank(core, &record);
    }
    return count;
}

unsigned mcePoll(struct MceCore *core, unsigned flags) {
    return mcePollBanks(core, flags, core->pollBanks);
}

unsigned mceThresholdInterrupt(struct MceCore *core) {
    return mcePollBanks(core, MCE_POLL_TIMESTAMP, core->thresholdBanks);
}

unsigned mceDeferredInterrupt(struct MceCore *core) {
    return mcePollBanks(core, MCE_POLL_TIMESTAMP, core->deferredBanks);
}

uint64_t mcePollDelay(const struct MceCore *core) {
    if (core->stormyBanks > 0) {
        return MCE_STORM_POLL_NS;
    }
    if (core->pollBanks == 0 || core->config->ignoreCe) {
        return 0;
    }
    return core->interval_ns;
}

void mcePolled(struct MceCore *core, bool logged) {
    if (core->stormyBanks == 0) {
        core->interval_ns =
            mceNextInterval(core->interval_ns, logged, (uint64_t)core->config->checkInterval_s * 1'000'000'000);
    }
}

// Linux's mce_gather_info: MCG_STATUS, and RIP and CS when it says they mean something; the TSC.
static struct MceRecord gatherInfo(const struct MceCore *core, const struct MceRegisters *registers) {
    struct MceRecord record = {.mcgStatus = readMsr(core, MSR_MCG_STATUS), .tsc = registers->tsc};
    if ((record.mcgStatus & (MCG_STATUS_RIPV | MCG_STATUS_EIPV)) != 0) {
        record.ip = registers->ip;
        record.cs = registers->cs;
    }
    return record;
}

// Linux's mce_no_way_out: the first valid bank graded a panic decides it, its registers read; the valid banks marked.
static bool noWayOut(struct MceCore *core, struct MceRecord *record, const struct MceRegisters *registers,
                     uint64_t *valid, const char **message) {
    for (unsigned bank = 0; bank < core->bankCount; bank++) {
        record->status = readMsr(core, bankRegister(core, bank, MCE_STATUS));
        if ((record->status & MCI_STATUS_VAL) == 0) {
            continue;
        }
        *valid |= 1ull << bank;
        record->bank = bank;
        enum MceContext context = mceErrorContext(record, registers->recoverable);
        if (mceSeverity(core, record, context, true, message) >= MCE_PANIC_SEVERITY) {
            readAux(core, record);
            return true;
        }
    }
    return false;
}

// Linux's mce_gen_pool_add: false when the pool is full, the record lost.
static bool queueRecord(struct MceCore *core, const struct MceRecord *record) {
    unsigned head = __atomic_load_n(&core->pendingHead, __ATOMIC_ACQUIRE);
    if (core->pendingTail - head == MCE_BANKS_MOST) {
        core->lost++;
        return false;
    }
    core->pending[core->pendingTail % MCE_BANKS_MOST] = *record;
    __atomic_store_n(&core->pendingTail, core->pendingTail + 1, __ATOMIC_RELEASE);
    return true;
}

// What a scan of the banks found: the worst grade, the error with it, the banks to clear.
struct Scan {
    enum MceSeverity worst;
    struct MceRecord final;
    uint64_t toClear;
};

// Linux's __mc_scan_banks: each valid bank's signalled error graded; corrected, deferred and UCNA ones left for the
// poll unless the core must panic; the others queued, their banks marked for clearing; the worst kept.
static void scanBanks(struct MceCore *core, const struct MceRecord *gathered, const struct MceRegisters *registers,
                      uint64_t valid, bool panicking, struct Scan *scan) {
    for (unsigned bank = 0; bank < core->bankCount; bank++) {
        if ((valid >> bank & 1) == 0 || core->banks[bank].ctl == 0) {
            continue;
        }
        struct MceRecord record = *gathered;
        record.bank = bank;
        record.status = readMsr(core, bankRegister(core, bank, MCE_STATUS));
        if ((record.status & MCI_STATUS_VAL) == 0) {
            continue;
        }
        uint64_t signalled = core->ser ? MCI_STATUS_S : MCI_STATUS_UC;
        if ((record.status & signalled) == 0 && !panicking) {
            continue;
        }
        enum MceSeverity severity =
            mceSeverity(core, &record, mceErrorContext(&record, registers->recoverable), true, nullptr);
        if ((severity == MCE_KEEP_SEVERITY || severity == MCE_UCNA_SEVERITY) && !panicking) {
            continue;
        }
        scan->toClear |= 1ull << bank;
        // Not enabled: cleared, but ignored.
        if (severity == MCE_NO_SEVERITY) {
            continue;
        }
        readAux(core, &record);
        queueRecord(core, &record);
        if (severity > scan->worst) {
            scan->final = record;
            scan->worst = severity;
        }
    }
}

static bool fatal(struct MceCore *core, struct McePanic *verdict, const char *message, const struct MceRecord *final,
                  const char *reason) {
    return mcePanicVerdict(core, verdict, message, core, final, reason);
}

// Linux's mce_check_crashing_cpu: an offline core (stopped by a panic, or not yet up) never joins the rendezvous, so
// it leaves at once, MCIP cleared, when it can go on (RIPV). Linux's other case, kdump's crashing_cpu, has no kdump
// here.
static bool offlineCoreLeaves(struct MceCore *core) {
    if (core->rendezvous == nullptr || core->rendezvous->ops->online(core->cpu.cpu)) {
        return false;
    }
    if ((readMsr(core, MSR_MCG_STATUS) & MCG_STATUS_RIPV) == 0) {
        return false;
    }
    writeMsr(core, MSR_MCG_STATUS, 0);
    return true;
}

// Linux's last word after a broadcast #MC's rendezvous: with none (or after a timeout), this core's own errors
// decide.
static bool endBroadcast(struct MceCore *core, int order, bool panicking, const struct Scan *scan, const char *reason,
                         struct McePanic *verdict) {
    core->seenSeverity = scan->worst;
    core->seen = scan->final;
    int end = mceRendezvousEnd(core, order, verdict);
    if (end == MCE_ORDER_PANIC) {
        return false;
    }
    if (end == MCE_ORDER_ALONE && (panicking || scan->worst >= MCE_PANIC_SEVERITY)) {
        return fatal(core, verdict, "Fatal machine check on current CPU", &scan->final, reason);
    }
    return true;
}

bool mceHandle(struct MceCore *core, const struct MceRegisters *registers, struct McePanic *verdict) {
    if (offlineCoreLeaves(core)) {
        return true;
    }
    core->exceptions++;
    struct MceRecord record = gatherInfo(core, registers);
    const char *reason = nullptr;
    uint64_t valid = 0;
    bool panicking = noWayOut(core, &record, registers, &valid, &reason);
    // AMD's #MC is always this core's alone; Intel's unless LMCE_S says so.
    bool local = core->cpu.vendor != MCE_VENDOR_INTEL || (record.mcgStatus & MCG_STATUS_LMCES) != 0;
    if (local && panicking) {
        return fatal(core, verdict, "Fatal local machine check", &record, reason);
    }
    int order = MCE_ORDER_ALONE;
    if (!local) {
        order = mceRendezvousStart(core, &panicking, verdict);
        if (order == MCE_ORDER_PANIC) {
            return false;
        }
    }
    struct Scan scan = {.final = record};
    scanBanks(core, &record, registers, valid, panicking, &scan);
    if (!panicking) {
        for (unsigned bank = 0; bank < core->bankCount; bank++) {
            if ((scan.toClear >> bank & 1) != 0) {
                writeMsr(core, bankRegister(core, bank, MCE_STATUS), 0);
            }
        }
    }
    if (!local && !endBroadcast(core, order, panicking, &scan, reason, verdict)) {
        return false;
    }
    if (local && scan.worst >= MCE_PANIC_SEVERITY) {
        mceSeverity(core, &scan.final, mceErrorContext(&scan.final, registers->recoverable), true, &reason);
        return fatal(core, verdict, "Local fatal machine check!", &scan.final, reason);
    }
    bool killCurrentTask = (record.mcgStatus & MCG_STATUS_RIPV) == 0;
    if (scan.worst == MCE_AR_SEVERITY || killCurrentTask) {
        // Where we differ, until processes (phase 4): Linux sends the task a SIGBUS or takes the page off
        // (kill_me_maybe); there is no user mode yet to come from. In the kernel, Linux's fixup_exception jumps to
        // recoverable code's exit, of which there is none yet either.
        if ((scan.final.cs & 3) == 3) {
            return fatal(core, verdict, "Machine check in user mode before processes", &scan.final, nullptr);
        }
        if (mceErrorContext(&scan.final, registers->recoverable) == MCE_IN_KERNEL_RECOV) {
            return fatal(core, verdict, "Failed kernel mode recovery", &scan.final, nullptr);
        }
    }
    writeMsr(core, MSR_MCG_STATUS, 0);
    return true;
}

bool mcePending(const struct MceCore *core) {
    return __atomic_load_n(&core->pendingTail, __ATOMIC_ACQUIRE) != core->pendingHead;
}

void mceDrain(struct MceCore *core) {
    // Linux's pr_warn_ratelimited in mce_gen_pool_add, said here, before the records that filled the pool, as the #MC
    // may not write the log.
    if (__atomic_exchange_n(&core->lost, 0, __ATOMIC_RELAXED) != 0) {
        logWriteLimitedTo(core->log, &core->poolFull, now(core), "mce_gen_pool_add", LOG_WARNING,
                          "MCE records pool full!");
    }
    unsigned tail = __atomic_load_n(&core->pendingTail, __ATOMIC_ACQUIRE);
    while (core->pendingHead != tail) {
        logRecord(core, &core->pending[core->pendingHead % MCE_BANKS_MOST], false);
        __atomic_store_n(&core->pendingHead, core->pendingHead + 1, __ATOMIC_RELEASE);
    }
}

// Linux's mce_cmp: the same error, for not printing the final one twice.
static bool sameError(const struct MceRecord *one, const struct MceRecord *other) {
    return one->bank == other->bank && one->status == other->status && one->addr == other->addr &&
           one->misc == other->misc;
}

// Core number's banks: with a rendezvous every core's (Linux's records pool is one for all), else core's alone.
static struct MceCore *reportedCore(struct MceCore *core, unsigned number) {
    if (core->rendezvous == nullptr) {
        return number == 0 ? core : nullptr;
    }
    return core->rendezvous->ops->core(number);
}

// The records core queued: corrected ones (pass 0) or uncorrected ones but the final (pass 1).
static void reportPending(struct MceCore *core, const struct McePanic *verdict, struct Log *log, unsigned pass) {
    for (unsigned index = core->pendingHead; index != core->pendingTail; index++) {
        const struct MceRecord *record = &core->pending[index % MCE_BANKS_MOST];
        bool uncorrected = (record->status & MCI_STATUS_UC) != 0;
        if (uncorrected != (pass == 1) || (uncorrected && verdict->hasFinal && sameError(record, &verdict->final))) {
            continue;
        }
        printRecord(core, log, record);
    }
}

void mcePanicReport(struct MceCore *core, const struct McePanic *verdict, struct Log *log) {
    if (verdict->notResponding) {
        char cores[LOG_LINE_MAX];
        bitmapFormatList(cores, sizeof(cores), core->rendezvous->missing, core->rendezvous->possible);
        logWriteTo(log, LOG_EMERG, LOG_PREFIX "CPUs not responding to MCE broadcast (may include false positives): %s",
                   cores);
    }
    if (verdict->waitForPanic) {
        return;
    }
    unsigned count = core->rendezvous != nullptr ? core->rendezvous->possible : 1;
    for (unsigned pass = 0; pass < 2; pass++) {
        for (unsigned number = 0; number < count; number++) {
            struct MceCore *owner = reportedCore(core, number);
            if (owner != nullptr) {
                reportPending(owner, verdict, log, pass);
            }
        }
    }
    for (unsigned number = 0; number < count; number++) {
        struct MceCore *owner = reportedCore(core, number);
        if (owner != nullptr) {
            owner->pendingHead = owner->pendingTail;
        }
    }
    if (verdict->hasFinal) {
        printRecord(verdict->finalCore != nullptr ? verdict->finalCore : core, log, &verdict->final);
    }
    if (verdict->reason != nullptr) {
        logWriteTo(log, LOG_EMERG, LOG_PREFIX HW_ERR "Machine check: %s", verdict->reason);
    }
}

uint64_t mceNextInterval(uint64_t interval_ns, bool logged, uint64_t longest_ns) {
    if (logged) {
        return interval_ns / 2 > MCE_POLL_SHORTEST_NS ? interval_ns / 2 : MCE_POLL_SHORTEST_NS;
    }
    return interval_ns * 2 < longest_ns ? interval_ns * 2 : longest_ns;
}

uint64_t mceRoundDeadline(uint64_t deadline_ns, uint64_t now_ns, unsigned cpu) {
    constexpr uint64_t second = 1'000'000'000;
    uint64_t skew = (uint64_t)cpu * 3'000'000;
    uint64_t skewed = deadline_ns + skew;
    uint64_t remainder = skewed % second;
    uint64_t rounded = remainder < second / 4 ? skewed - remainder : skewed - remainder + second;
    if (rounded < skew || rounded - skew <= now_ns) {
        return deadline_ns;
    }
    return rounded - skew;
}
