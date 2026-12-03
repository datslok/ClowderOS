// The machine-check banks' fakes for the tests (mce/mce.h): MSRs as a table, a local APIC, the TSC, a log and a
// clock; reset and started set a core up.
#pragma once

#include <string.h>

#include "log/log.h"
#include "log_helpers.h"
#include "mce/mce.h"
#include "settings/settings.h"
#include "test.h"

// MSRs as a small table, unknown ones reading 0; every write and the CR4.MCE switch kept in order.
static constexpr unsigned FAKE_MSRS_MOST = 1024;
static struct {
    uint32_t msr;
    uint64_t value;
} msrs[FAKE_MSRS_MOST];
static unsigned msrCount;
static uint32_t written[FAKE_MSRS_MOST];
static uint64_t writtenValues[FAKE_MSRS_MOST];
static unsigned writeCount;
// The writes before CR4.MCE was set, or -1 while it is not.
static int enabledAfter;

static uint64_t *slot(uint32_t msr) {
    for (unsigned index = 0; index < msrCount; index++) {
        if (msrs[index].msr == msr) {
            return &msrs[index].value;
        }
    }
    msrs[msrCount].msr = msr;
    msrs[msrCount].value = 0;
    return &msrs[msrCount++].value;
}

static uint64_t fakeRead(void *, uint32_t msr) {
    return *slot(msr);
}

// A bank that is not there: its CTL keeps reading 0 whatever is written.
static uint32_t absentCtl;

// A register whose writes do not stick, as a CTL2 without CMCI: it keeps its value.
static uint32_t readOnly;

static void fakeWrite(void *, uint32_t msr, uint64_t value) {
    if (msr != readOnly) {
        *slot(msr) = msr == absentCtl ? 0 : value;
    }
    written[writeCount] = msr;
    writtenValues[writeCount++] = value;
}

static void fakeEnable(void *) {
    enabledAfter = (int)writeCount;
}

// The local APIC's registers, one each 16 bytes up to 0x530; each core's own, by the context (the core's number).
static constexpr unsigned FAKE_CORES = 2;
static uint32_t apicRegisters[FAKE_CORES][0x54];
static unsigned apicWrites;

static uint32_t fakeApicRead(void *context, uint32_t reg) {
    return apicRegisters[(uintptr_t)context][reg >> 4];
}

static void fakeApicWrite(void *context, uint32_t reg, uint32_t value) {
    apicRegisters[(uintptr_t)context][reg >> 4] = value;
    apicWrites++;
}

static uint64_t fakeTsc;

static uint64_t fakeReadTsc(void *) {
    return fakeTsc;
}

static const struct MceOps FAKE_OPS = {.read = fakeRead,
                                       .write = fakeWrite,
                                       .enable = fakeEnable,
                                       .apicRead = fakeApicRead,
                                       .apicWrite = fakeApicWrite,
                                       .readTsc = fakeReadTsc};
static struct MceShared shared;

// The addresses as the manuals give them, not through the code's own arithmetic.
[[maybe_unused]] static uint32_t legacy(unsigned bank, unsigned reg) {
    return 0x400 + 4 * bank + reg;
}
[[maybe_unused]] static uint32_t smca(unsigned bank, unsigned reg) {
    return 0xc0002000 + 0x10 * bank + reg;
}

// Where the write to msr came in order; -1 when it never did.
[[maybe_unused]] static int writeIndex(uint32_t msr) {
    for (unsigned index = 0; index < writeCount; index++) {
        if (written[index] == msr) {
            return (int)index;
        }
    }
    return -1;
}

static char logStorage[16384];
static struct Log log;
static struct Collected seen;
static struct LogConsole console;
static struct MceCore core;
static uint64_t now_ns;

static uint64_t clock(void) {
    return now_ns;
}

static void ignore(void *, const char *, va_list) {}
static unsigned refused;
static void countRefused(void *, const char *, va_list) {
    refused++;
}

static void apply(const char *line) {
    struct SettingsUnknown unknown;
    const struct SettingsReport report = {.error = countRefused, .notice = ignore};
    settingsApply(line, &mceSettings, 1, &report, &unknown);
}

// Zen 3 (family 0x19 model 0x21), SMCA, 16 banks. Each test changes what it needs before mceStartCore.
static const struct MceCpu ZEN = {.available = true,
                                  .smca = true,
                                  .vendor = MCE_VENDOR_AMD,
                                  .family = 0x19,
                                  .model = 0x21,
                                  .signature = 0xa20f10,
                                  .apicId = 0,
                                  .microcode = 0xa201016};
// QEMU's qemu64: AMD family 15, no SMCA, 10 banks, MCG_CTL and SER.
static const struct MceCpu QEMU64 = {.available = true,
                                     .vendor = MCE_VENDOR_AMD,
                                     .family = 0xf,
                                     .model = 0x6b,
                                     .signature = 0x60fb1,
                                     .microcode = 0x1000065};
// Skylake: Intel family 6 model 0x5e.
static const struct MceCpu SKYLAKE = {
    .available = true, .vendor = MCE_VENDOR_INTEL, .family = 6, .model = 0x5e, .signature = 0x506e3, .microcode = 0xf0};

static void reset(const char *settings, struct MceCpu cpu, uint64_t cap) {
    msrCount = 0;
    writeCount = 0;
    enabledAfter = -1;
    absentCtl = 0;
    readOnly = 0;
    refused = 0;
    now_ns = 0;
    mceConfig = MCE_CONFIG_DEFAULT;
    apply(settings);
    *slot(0x179) = cap;
    log = (struct Log){.buffer = {.storage = logStorage, .size = sizeof(logStorage)},
                       .clock_ns = clock,
                       .consoleLevel = LOG_CONSOLE_LEVEL_DEBUG};
    seen = (struct Collected){};
    console = (struct LogConsole){.write = collectWrite, .context = &seen};
    logAddConsole(&log, &console);
    memset(apicRegisters, 0, sizeof(apicRegisters));
    // The extended LVT entries masked, as after a reset.
    for (unsigned fakeCore = 0; fakeCore < FAKE_CORES; fakeCore++) {
        for (unsigned entry = 0; entry < MCE_EILVT_COUNT; entry++) {
            apicRegisters[fakeCore][0x50 + entry] = MCE_APIC_LVT_MASKED;
        }
    }
    apicWrites = 0;
    fakeTsc = 0;
    shared = (struct MceShared){};
    core = (struct MceCore){
        .ops = &FAKE_OPS, .cpu = cpu, .config = &mceConfig, .shared = &shared, .log = &log, .clock_ns = clock};
}

// The second fake core: the same MSRs (as a bank two cores see), its own APIC; after reset.
[[maybe_unused]] static struct MceCore secondCore(struct MceCpu cpu) {
    cpu.cpu = 1;
    return (struct MceCore){.ops = &FAKE_OPS,
                            .context = (void *)(uintptr_t)1,
                            .cpu = cpu,
                            .config = &mceConfig,
                            .shared = &shared,
                            .log = &log,
                            .clock_ns = clock};
}

[[maybe_unused]] static bool logged(const char *text) {
    return strstr(seen.text, text) != nullptr;
}

[[maybe_unused]] static unsigned timesLogged(const char *text) {
    unsigned count = 0;
    for (const char *at = strstr(seen.text, text); at != nullptr; at = strstr(at + 1, text)) {
        count++;
    }
    return count;
}

static constexpr uint64_t CAP_10_BANKS = 10 | 1ull << 8 | 1ull << 24;
static constexpr uint64_t CORRECTED = 1ull << 63 | 1ull << 60;
static constexpr uint64_t UNCORRECTED = 1ull << 63 | 1ull << 61 | 1ull << 60;

[[maybe_unused]] static void started(const char *settings, struct MceCpu cpu, uint64_t cap) {
    reset(settings, cpu, cap);
    mceStartCore(&core);
    seen = (struct Collected){};
    writeCount = 0;
}
