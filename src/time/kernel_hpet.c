#include "time/kernel_hpet.h"

#include "acpi/acpi.h"
#include "acpi/hpet.h"
#include "arch/cpu.h"
#include "lib/errno.h"
#include "lib/value.h"
#define LOG_PREFIX "hpet: "
#include "log/log.h"
#include "time/hpet.h"

struct HpetConfig {
    bool disabled;
    bool force;
};
static struct HpetConfig hpetConfig;

// One of hpet='s words: disable, force. Linux's verbose (a dump of the registers) is not offered, and a word Linux
// would skip is refused, as any setting's bad value is.
static int setWord(struct HpetConfig *config, const char *word, size_t length) {
    if (valueIs(word, length, "disable")) {
        config->disabled = true;
    } else if (valueIs(word, length, "force")) {
        config->force = true;
    } else {
        return -EINVAL;
    }
    return 0;
}

// Linux's hpet_setup: the words split at commas. All are checked before any is set, so a refused value changes
// nothing, as any setting's.
static int setOption(void *variable, const char *value, size_t length) {
    if (value == nullptr) {
        return -EINVAL;
    }
    struct HpetConfig config = *(struct HpetConfig *)variable;
    size_t start = 0;
    for (size_t end = 0; end <= length; end++) {
        if (end == length || value[end] == ',') {
            int error = setWord(&config, value + start, end - start);
            if (error != 0) {
                return error;
            }
            start = end + 1;
        }
    }
    *(struct HpetConfig *)variable = config;
    return 0;
}

static const struct Setting HPET_SETTINGS[] = {
    {.name = "hpet", .type = SETTING_HANDLER, .variable = &hpetConfig, .handler = setOption},
    {.name = "nohpet", .type = SETTING_BOOL, .variable = &hpetConfig.disabled},
};
const struct SettingsTable hpetSettings = SETTINGS_TABLE(HPET_SETTINGS);

static struct Hpet kernelHpet;
static volatile uint8_t *registersBase;

static volatile uint32_t *word(unsigned offset) {
    return (volatile uint32_t *)(registersBase + offset);
}

static uint32_t readRegister(void *, unsigned offset) {
    return *word(offset);
}

static void writeRegister(void *, unsigned offset, uint32_t value) {
    *word(offset) = value;
}

static uint64_t readTsc(void *) {
    return cpuReadTsc();
}

// One 64-bit load: the spec allows it at 0xf0 (2.3), and it cannot tear as two 32-bit halves can (2.4.7).
static uint64_t readWide(void *) {
    return *(volatile uint64_t *)(registersBase + HPET_COUNTER);
}

static uint64_t readNarrow(void *) {
    return *word(HPET_COUNTER);
}

static const struct HpetRegisters registers = {.read = readRegister, .write = writeRegister, .readTsc = readTsc};
static struct ClockCounter hpetCounter;
static struct HpetEvent hpetEvent;

static bool readTable(struct HpetTable *table) {
    struct AcpiTables *tables = acpiKernelTables();
    struct AcpiTable *entry = acpiTableFind(tables, "HPET", 0);
    if (entry == nullptr) {
        return false;
    }
    const uint8_t *bytes = nullptr;
    int error = acpiTableMap(tables, entry, (const void **)&bytes);
    if (error != 0) {
        logWarning("table not mapped (error %d)", error);
        return false;
    }
    error = hpetTableRead(table, bytes, entry->header.length, hpetConfig.force);
    acpiTableUnmap(tables, bytes);
    return error == 0;
}

// Linux's hpet_is_pc10_damaged. Not under a hypervisor: its HPET is emulated and never sleeps, and its MSR 0xe2 may
// fault, which nothing catches before rdmsr_safe (ROADMAP.md, phase 4).
static bool pc10Damaged(void) {
    if (cpuHas(CPU_HYPERVISOR) || cpuid(0, 0).eax < 5) {
        return false;
    }
    struct CpuidResult mwait = cpuid(5, 0);
    if (!hpetPc10Supported(cpuIsIntel(), cpuHas(CPU_MWAIT), mwait.ecx, mwait.edx) ||
        !hpetPc10Enabled(cpuReadMsr(MSR_PKG_CST_CONFIG_CONTROL))) {
        return false;
    }
    if (hpetConfig.force) {
        logWarning("HPET force enabled via command line, but dysfunctional in PC10.");
        return false;
    }
    logInfo("HPET dysfunctional in PC10. Force disabled.");
    return true;
}

// Linux's drivers/char/hpet.c line, without its "at MMIO ..., IRQs ..." one: no channel interrupts here.
static void logCounter(void) {
    logWriteTo(&kernelLog, LOG_INFO, "hpet0: %u comparators, %d-bit %u.%06u MHz counter", kernelHpet.channels,
               kernelHpet.wide ? 64 : 32, (unsigned)(kernelHpet.hz / 1'000'000), (unsigned)(kernelHpet.hz % 1'000'000));
}

const struct ClockCounter *hpetKernelStart(const struct HpetMapping *mapping) {
    struct HpetTable table;
    if (hpetConfig.disabled || !readTable(&table) || pc10Damaged()) {
        return nullptr;
    }
    void *address = nullptr;
    int error = mapping->map(table.base, HPET_SIZE, &address);
    if (error != 0) {
        logWarning("registers at %#llx not mapped (error %d)", (unsigned long long)table.base, error);
        return nullptr;
    }
    registersBase = address;
    if (hpetStart(&kernelHpet, &registers) != 0) {
        mapping->unmap(address);
        registersBase = nullptr;
        return nullptr;
    }
    logCounter();
    hpetCounter = (struct ClockCounter){
        .name = "hpet",
        .title = "the HPET",
        .read = kernelHpet.wide ? readWide : readNarrow,
        .mask = kernelHpet.wide ? UINT64_MAX : UINT32_MAX,
        .hz = kernelHpet.hz,
    };
    return &hpetCounter;
}

bool hpetKernelEventStart(void) {
    return registersBase != nullptr && hpetEventStart(&hpetEvent, &registers, readRegister(nullptr, HPET_ID)) == 0;
}

void hpetKernelEventArm(uint64_t waitNs) {
    hpetEventArm(&hpetEvent, hpetCyclesFor(waitNs, kernelHpet.hz));
}

void hpetKernelEventStop(void) {
    hpetEventStop(&hpetEvent);
}
