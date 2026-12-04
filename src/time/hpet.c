#include "time/hpet.h"

#include "lib/errno.h"
#include "lib/time_units.h"
#define LOG_PREFIX "hpet: "
#include "log/log.h"

// CPUID 5 ECX: MWAIT's extensions are enumerated, and it breaks on interrupts.
static constexpr uint32_t CPUID5_ECX_EXTENSIONS_SUPPORTED = 1u << 0;
static constexpr uint32_t CPUID5_ECX_INTERRUPT_BREAK = 1u << 1;
// CPUID 5 EDX bits 31:28: C7's substates, which PC10 rides on (Linux's mwait_pc10_supported).
static constexpr uint32_t CPUID5_EDX_PC10_SUBSTATES = 0xfu << 28;
static constexpr uint64_t PKG_CST_LIMIT = 0xf;
static constexpr uint64_t PKG_CST_LIMIT_PC10 = 8;

static uint32_t readRegister(const struct HpetRegisters *registers, unsigned offset) {
    return registers->read(registers->context, offset);
}

static void writeRegister(const struct HpetRegisters *registers, unsigned offset, uint32_t value) {
    registers->write(registers->context, offset, value);
}

static bool configWorking(const struct HpetRegisters *registers) {
    for (unsigned i = 0; i < HPET_CFG_TRIES; i++) {
        if (readRegister(registers, HPET_CFG) != UINT32_MAX) {
            return true;
        }
    }
    logWarning("Config register invalid. Disabling HPET");
    return false;
}

// Linux's sanitising: what firmware left running stops, and bits it does not know are warned of.
static void clearConfiguration(const struct HpetRegisters *registers, unsigned channels) {
    uint32_t config = readRegister(registers, HPET_CFG) & ~(HPET_CFG_ENABLE | HPET_CFG_LEGACY);
    writeRegister(registers, HPET_CFG, config);
    if (config != 0) {
        logWarning("Global config: Unknown bits %#x", (unsigned)config);
    }
    for (unsigned channel = 0; channel < channels; channel++) {
        unsigned offset = hpetChannelConfig(channel);
        config = readRegister(registers, offset) & ~(HPET_TN_ENABLE | HPET_TN_LEVEL | HPET_TN_FSB);
        writeRegister(registers, offset, config);
        config &= ~(HPET_TN_PERIODIC | HPET_TN_PERIODIC_CAP | HPET_TN_64BIT_CAP | HPET_TN_32BIT | HPET_TN_ROUTE |
                    HPET_TN_FSB_CAP);
        if (config != 0) {
            logWarning("Channel #%u config: Unknown bits %#x", channel, (unsigned)config);
        }
    }
}

// Linux's hpet_restart_counter: stopped, both halves zeroed (written only while stopped, spec 2.3.7), started.
static void restartCounter(const struct HpetRegisters *registers) {
    writeRegister(registers, HPET_CFG, readRegister(registers, HPET_CFG) & ~HPET_CFG_ENABLE);
    writeRegister(registers, HPET_COUNTER, 0);
    writeRegister(registers, HPET_COUNTER + 4, 0);
    writeRegister(registers, HPET_CFG, readRegister(registers, HPET_CFG) | HPET_CFG_ENABLE);
}

static bool counting(const struct HpetRegisters *registers) {
    restartCounter(registers);
    uint32_t first = readRegister(registers, HPET_COUNTER);
    uint64_t start = registers->readTsc(registers->context);
    do {
        if (readRegister(registers, HPET_COUNTER) != first) {
            return true;
        }
    } while (registers->readTsc(registers->context) - start < HPET_COUNTING_CYCLES);
    logWarning("Counter not counting. HPET disabled");
    return false;
}

int hpetStart(struct Hpet *hpet, const struct HpetRegisters *registers) {
    *hpet = (struct Hpet){0};
    if (!configWorking(registers)) {
        return -ENODEV;
    }
    uint32_t period = readRegister(registers, HPET_PERIOD);
    if (period < HPET_MIN_PERIOD || period > HPET_MAX_PERIOD) {
        // Linux turns the HPET off without a word; a line says why the clock is not on it.
        logWarning("period %u fs, outside %u-%u: HPET disabled", (unsigned)period, (unsigned)HPET_MIN_PERIOD,
                   (unsigned)HPET_MAX_PERIOD);
        return -ENODEV;
    }
    uint32_t id = readRegister(registers, HPET_ID);
    unsigned channels = ((id & HPET_ID_NUMBER) >> HPET_ID_NUMBER_SHIFT) + 1;
    clearConfiguration(registers, channels);
    if (!counting(registers)) {
        return -ENODEV;
    }
    *hpet = (struct Hpet){
        .periodFs = period,
        .hz = FS_PER_SECOND / period,
        .channels = channels,
        .wide = (id & HPET_ID_64BIT) != 0,
    };
    return 0;
}

int hpetEventStart(struct HpetEvent *event, const struct HpetRegisters *registers, uint32_t id) {
    if ((id & HPET_ID_LEGSUP) == 0) {
        return -ENODEV;
    }
    *event = (struct HpetEvent){.registers = registers};
    writeRegister(registers, HPET_CFG, readRegister(registers, HPET_CFG) | HPET_CFG_LEGACY);
    unsigned offset = hpetChannelConfig(0);
    uint32_t config = readRegister(registers, offset) & ~(HPET_TN_PERIODIC | HPET_TN_ENABLE);
    writeRegister(registers, offset, config | HPET_TN_32BIT);
    return 0;
}

// Linux's hpet_clkevt_set_next_event, its check in 32 bits as the comparator's; then FreeBSD's doubling.
unsigned hpetEventArm(struct HpetEvent *event, uint64_t cycles) {
    const struct HpetRegisters *registers = event->registers;
    uint32_t delta = cycles < HPET_MIN_PROG_DELTA   ? HPET_MIN_PROG_DELTA
                     : cycles > HPET_MAX_PROG_DELTA ? HPET_MAX_PROG_DELTA
                                                    : (uint32_t)cycles;
    for (unsigned retries = 0;; retries++) {
        uint32_t target = readRegister(registers, HPET_COUNTER) + delta;
        writeRegister(registers, hpetChannelComparator(0), target);
        if (!event->enabled) {
            unsigned offset = hpetChannelConfig(0);
            writeRegister(registers, offset, readRegister(registers, offset) | HPET_TN_ENABLE);
            event->enabled = true;
        }
        if ((int32_t)(target - readRegister(registers, HPET_COUNTER)) >= (int32_t)HPET_MIN_CYCLES) {
            return retries;
        }
        delta = delta > HPET_MAX_PROG_DELTA / 2 ? HPET_MAX_PROG_DELTA : delta * 2;
    }
}

void hpetEventStop(struct HpetEvent *event) {
    unsigned offset = hpetChannelConfig(0);
    writeRegister(event->registers, offset, readRegister(event->registers, offset) & ~HPET_TN_ENABLE);
    event->enabled = false;
}

uint64_t hpetCyclesFor(uint64_t ns, uint64_t hz) {
    unsigned __int128 cycles = ((unsigned __int128)ns * hz + NS_PER_SECOND - 1) / NS_PER_SECOND;
    return cycles > UINT64_MAX ? UINT64_MAX : (uint64_t)cycles;
}

bool hpetPc10Supported(bool intel, bool mwait, uint32_t cpuid5Ecx, uint32_t cpuid5Edx) {
    return intel && mwait && (cpuid5Ecx & CPUID5_ECX_EXTENSIONS_SUPPORTED) != 0 &&
           (cpuid5Ecx & CPUID5_ECX_INTERRUPT_BREAK) != 0 && (cpuid5Edx & CPUID5_EDX_PC10_SUBSTATES) != 0;
}

bool hpetPc10Enabled(uint64_t pkgCstConfig) {
    return (pkgCstConfig & PKG_CST_LIMIT) >= PKG_CST_LIMIT_PC10;
}
