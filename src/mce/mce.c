#define LOG_PREFIX "mce: "
#include "mce/mce.h"

#include <limits.h>

#include "lib/errno.h"
#include "lib/format.h"
#include "lib/value.h"

// Linux's HW_ERR, before every line of a record, which tools parse.
#define HW_ERR "[Hardware Error]: "

struct MceConfig mceConfig = MCE_CONFIG_DEFAULT;

static bool wordIs(const char *value, size_t length, const char *word) {
    size_t index = 0;
    while (index < length && word[index] != '\0' && value[index] == word[index]) {
        index++;
    }
    return index == length && word[index] == '\0';
}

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
        if (wordIs(value, length, flags[index].word)) {
            *flags[index].flag = true;
            return 0;
        }
    }
    if (wordIs(value, length, "off")) {
        config->disabled = 1;
    } else if (wordIs(value, length, "bootlog") || wordIs(value, length, "nobootlog")) {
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

// Linux's mca_msr_reg: SMCA's banks 0x10 apart from 0xc0002000, the others 4 apart from 0x400.
static uint32_t bankRegister(const struct MceCore *core, unsigned bank, enum MceRegister reg) {
    if (core->cpu.smca) {
        return MSR_SMCA_MC0_CTL + 0x10 * bank + reg;
    }
    return MSR_MC0_CTL + 4 * bank + reg;
}

static uint64_t readMsr(const struct MceCore *core, uint32_t msr) {
    return core->ops->read(core->context, msr);
}

static void writeMsr(const struct MceCore *core, uint32_t msr, uint64_t value) {
    core->ops->write(core->context, msr, value);
}

static uint64_t now(const struct MceCore *core) {
    return core->clock_ns != nullptr ? core->clock_ns() : 0;
}

// Linux's __mcheck_cpu_cap_init: the banks counted, at most 64, each to be written all ones.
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
        return cpu->family > 6 || (cpu->family == 6 && cpu->model >= 0xe);
    }
    return true;
}

// Linux's smca_configure, the interrupt bits left for CMCI's step: McaX set, so uncorrected errors are the OS's.
static void configureSmca(struct MceCore *core, unsigned bank) {
    uint32_t msr = bankRegister(core, bank, MCE_CONFIG);
    uint64_t config = readMsr(core, msr);
    core->banks[bank].lsbInStatus = (config & MCA_CONFIG_LSB_IN_STATUS) != 0;
    core->banks[bank].paddrv = (config & MCA_CONFIG_PADDRV) != 0;
    writeMsr(core, msr, config | MCA_CONFIG_MCAX);
}

// Linux's __mcheck_cpu_init_vendor, so far: Intel's P6 family before Nehalem (model 0x1a), whose bank 0 CTL is
// reserved (SDM 18.3.2.1; FreeBSD's mca.c, Linux's older intel quirk: bank 0 not initialised); AMD's K8 GART erratum,
// bank 4's bit 10 (amd_apply_cpu_quirks; its K7 bank 0 quirk is for a 32-bit CPU); SMCA. CMCI comes with its step.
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

bool mceStartCore(struct MceCore *core) {
    if (core->config->disabled != 0 || !core->cpu.available) {
        return false;
    }
    countBanks(core);
    core->bootlog = bootlogWanted(core);
    core->eventsLogged = (struct RateLimit){.interval_ns = 60'000'000'000, .burst = 2};
    core->mcelogHint = (struct RateLimit)RATE_LIMIT_DEFAULT;
    core->interval_ns = (uint64_t)core->config->checkInterval_s * 1'000'000'000;
    startVendor(core);
    if (core->bootlog) {
        mcePoll(core, MCE_POLL_UC);
    }
    prepareBanks(core);
    core->ops->enable(core->context);
    // Ours: Linux says nothing here.
    const char *smca = core->cpu.smca ? " (SMCA)" : "";
    if (core->config->ignoreCe || core->config->checkInterval_s == 0) {
        logWriteTo(core->log, LOG_INFO, LOG_PREFIX "CPU %u: %u banks%s, not polled", core->cpu.cpu, core->bankCount,
                   smca);
    } else {
        logWriteTo(core->log, LOG_INFO, LOG_PREFIX "CPU %u: %u banks%s, polled every %d s", core->cpu.cpu,
                   core->bankCount, smca, core->config->checkInterval_s);
    }
    return true;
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

// Linux's clear_bank and amd_clear_bank: an SMCA deferred error's DESTAT cleared; STATUS too, unless the error was
// read from DESTAT.
static void clearBank(struct MceCore *core, const struct MceRecord *record) {
    if (core->cpu.smca && (record->status & MCI_STATUS_DEFERRED) != 0) {
        writeMsr(core, bankRegister(core, record->bank, MCE_DESTAT), 0);
    }
    if (record->deferredRegisters) {
        return;
    }
    writeMsr(core, bankRegister(core, record->bank, MCE_STATUS), 0);
}

// Linux's __print_mce and print_mce: the lines tools parse. Every record, as nothing yet claims one (Linux's
// mce_default_notifier prints those no consumer handled, all of them with mce=print_all).
static void printRecord(struct MceCore *core, const struct MceRecord *record) {
    struct Log *log = core->log;
    const struct MceCpu *cpu = &core->cpu;
    const char *exception = (record->mcgStatus & MCG_STATUS_MCIP) != 0 ? " Exception" : "";
    logWriteTo(log, LOG_EMERG, LOG_PREFIX HW_ERR "CPU %u: Machine Check%s: %llx Bank %u: %016llx", cpu->cpu, exception,
               (unsigned long long)record->mcgStatus, record->bank, (unsigned long long)record->status);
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

// Linux's mce_log then its notifiers: mce_early_notifier's mce_notify_irq, at most twice a minute, then the record.
static void logRecord(struct MceCore *core, const struct MceRecord *record) {
    core->logged++;
    logWriteLimitedTo(core->log, &core->eventsLogged, now(core), "mce_notify_irq", LOG_INFO,
                      LOG_PREFIX HW_ERR "Machine check events logged");
    printRecord(core, record);
}

unsigned mcePoll(struct MceCore *core, unsigned flags) {
    uint64_t mcgStatus = readMsr(core, MSR_MCG_STATUS);
    unsigned count = 0;
    for (unsigned bank = 0; bank < core->bankCount; bank++) {
        if (core->banks[bank].ctl == 0) {
            continue;
        }
        struct MceRecord record = {
            .bank = bank,
            .mcgStatus = mcgStatus,
            .status = readMsr(core, bankRegister(core, bank, MCE_STATUS)),
        };
        if (!shouldLog(core, flags, &record)) {
            continue;
        }
        readAux(core, &record);
        if (!core->config->dontLogCe || usableAddress(core, &record)) {
            logRecord(core, &record);
            count++;
        }
        clearBank(core, &record);
    }
    return count;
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
