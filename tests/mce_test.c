// The machine-check banks (mce/mce.h) on fake MSRs: Linux's mcheck_cpu_init order and quirks, its machine_check_poll,
// its record lines and settings, the poll's interval (arch/x86/kernel/cpu/mce/core.c, amd.c, asm/mce.h).
#include <string.h>

#include "lib/errno.h"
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

static void fakeWrite(void *, uint32_t msr, uint64_t value) {
    *slot(msr) = msr == absentCtl ? 0 : value;
    written[writeCount] = msr;
    writtenValues[writeCount++] = value;
}

static void fakeEnable(void *) {
    enabledAfter = (int)writeCount;
}

static const struct MceOps FAKE_OPS = {.read = fakeRead, .write = fakeWrite, .enable = fakeEnable};

// The addresses as the manuals give them, not through the code's own arithmetic.
static uint32_t legacy(unsigned bank, unsigned reg) {
    return 0x400 + 4 * bank + reg;
}
static uint32_t smca(unsigned bank, unsigned reg) {
    return 0xc0002000 + 0x10 * bank + reg;
}

// Where the write to msr came in order; -1 when it never did.
static int writeIndex(uint32_t msr) {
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
    core = (struct MceCore){.ops = &FAKE_OPS, .cpu = cpu, .config = &mceConfig, .log = &log, .clock_ns = clock};
}

static bool logged(const char *text) {
    return strstr(seen.text, text) != nullptr;
}

static unsigned timesLogged(const char *text) {
    unsigned count = 0;
    for (const char *at = strstr(seen.text, text); at != nullptr; at = strstr(at + 1, text)) {
        count++;
    }
    return count;
}

static constexpr uint64_t CAP_10_BANKS = 10 | 1ull << 8 | 1ull << 24;
static constexpr uint64_t CORRECTED = 1ull << 63 | 1ull << 60;
static constexpr uint64_t UNCORRECTED = 1ull << 63 | 1ull << 61 | 1ull << 60;

// --- The settings ---

// Linux's mcheck_enable: each mce= word sets its own flag, so they add up; nomce is mce=off.
TEST(mceWordsAddUp) {
    reset("mce=dont_log_ce mce=nobootlog mce=print_all mce=ignore_ce", QEMU64, 0);
    CHECK(mceConfig.dontLogCe);
    CHECK_EQUAL(mceConfig.bootlog, 0);
    CHECK(mceConfig.printAll);
    CHECK(mceConfig.ignoreCe);
    CHECK_EQUAL(mceConfig.disabled, 0);
    reset("mce=no_cmci mce=no_lmce mce=bios_cmci_threshold mce=recovery mce=bootlog mce=500000", QEMU64, 0);
    CHECK(mceConfig.cmciDisabled && mceConfig.lmceDisabled && mceConfig.biosCmciThreshold && mceConfig.recovery);
    CHECK_EQUAL(mceConfig.bootlog, 1);
    CHECK_EQUAL(mceConfig.monarchTimeout_us, 500000);
    CHECK_EQUAL(refused, 0u);
    reset("mce=off", QEMU64, 0);
    CHECK_EQUAL(mceConfig.disabled, 1);
    reset("nomce", QEMU64, 0);
    CHECK_EQUAL(mceConfig.disabled, 1);
}

// A bare mce is Linux's switch for the 32-bit Pentium's machine checks: nothing on x86-64. An unknown word is
// refused, its flag untouched.
TEST(mceRefusesUnknownWords) {
    reset("mce mce=offf mce= mce=x1", QEMU64, 0);
    CHECK_EQUAL(refused, 3u);
    CHECK_EQUAL(mceConfig.disabled, 0);
    CHECK_EQUAL(mceConfig.bootlog, -1);
}

TEST(mceCheckIntervalIsSet) {
    reset("mce.check_interval=1", QEMU64, 0);
    CHECK_EQUAL(mceConfig.checkInterval_s, 1);
    reset("mce.check_interval=-1", QEMU64, 0);
    CHECK_EQUAL(refused, 1u);
    CHECK_EQUAL(mceConfig.checkInterval_s, MCE_CHECK_INTERVAL_S);
}

// --- Starting a core ---

// Without MCE and MCA, or with mce=off: no register touched, CR4.MCE left clear.
TEST(mceLeavesACpuWithoutItAlone) {
    struct MceCpu without = QEMU64;
    without.available = false;
    reset("", without, CAP_10_BANKS);
    CHECK(!mceStartCore(&core));
    CHECK_EQUAL(writeCount, 0u);
    CHECK_EQUAL(enabledAfter, -1);
    reset("mce=off", QEMU64, CAP_10_BANKS);
    CHECK(!mceStartCore(&core));
    CHECK_EQUAL(writeCount, 0u);
    CHECK_EQUAL(enabledAfter, -1);
}

// Linux's order: MCG_CTL all ones, then each bank's CTL all ones and its STATUS cleared, CR4.MCE last.
TEST(mceStartsInLinuxsOrder) {
    reset("", SKYLAKE, CAP_10_BANKS);
    for (unsigned bank = 0; bank < 10; bank++) {
        *slot(legacy(bank, 0)) = ~0ull;
    }
    CHECK(mceStartCore(&core));
    CHECK_EQUAL(core.bankCount, 10u);
    CHECK(core.ser);
    REQUIRE_EQUAL(writeIndex(0x17b), 0);
    CHECK_EQUAL(writtenValues[0], ~0ull);
    for (unsigned bank = 0; bank < 10; bank++) {
        int ctl = writeIndex(legacy(bank, 0));
        int status = writeIndex(legacy(bank, 1));
        REQUIRE(ctl > 0 && status == ctl + 1);
        CHECK_EQUAL(writtenValues[ctl], ~0ull);
        CHECK_EQUAL(writtenValues[status], 0u);
        CHECK(core.banks[bank].init);
    }
    CHECK_EQUAL(enabledAfter, (int)writeCount);
    CHECK(logged("] mce: CPU 0: 10 banks, polled every 300 s\n"));
}

// No MCG_CTL without its bit in MCG_CAP; a CTL reading back 0 is a bank that is not there; past 64 banks, Linux's
// warning and 64.
TEST(mceCountsTheBanks) {
    reset("", SKYLAKE, 4);
    absentCtl = legacy(0, 0);
    CHECK(mceStartCore(&core));
    CHECK_EQUAL(writeIndex(0x17b), -1);
    CHECK(!core.banks[0].init);
    CHECK(core.banks[1].init);
    reset("", SKYLAKE, 100);
    CHECK(mceStartCore(&core));
    CHECK_EQUAL(core.bankCount, 64u);
    CHECK(logged("] mce: Using only 64 machine check banks out of 100\n"));
}

// AMD family 15 (K8): bank 4's bit 10 off, a GART erratum (Linux's amd_apply_cpu_quirks).
TEST(mceTurnsOffTheGartBit) {
    reset("", QEMU64, CAP_10_BANKS);
    mceStartCore(&core);
    CHECK_EQUAL(writtenValues[writeIndex(legacy(4, 0))], ~(1ull << 10));
    CHECK_EQUAL(writtenValues[writeIndex(legacy(3, 0))], ~0ull);
    reset("", QEMU64, 4);
    mceStartCore(&core);
    CHECK_EQUAL(writtenValues[writeIndex(legacy(3, 0))], ~0ull);
}

// Intel family 6 before model 0x1a (Nehalem): bank 0's CTL is reserved and never written (SDM 18.3.2.1), bank 0
// still polled.
TEST(mceLeavesOldIntelsBankZeroAlone) {
    struct MceCpu core2 = SKYLAKE;
    core2.model = 0x17;
    reset("", core2, CAP_10_BANKS);
    mceStartCore(&core);
    CHECK_EQUAL(writeIndex(legacy(0, 0)), -1);
    CHECK_EQUAL(writeIndex(legacy(0, 1)), -1);
    CHECK(writeIndex(legacy(1, 0)) >= 0);
    *slot(legacy(0, 1)) = CORRECTED;
    CHECK_EQUAL(mcePoll(&core, 0), 1u);
    struct MceCpu nehalem = SKYLAKE;
    nehalem.model = 0x1a;
    reset("", nehalem, CAP_10_BANKS);
    mceStartCore(&core);
    CHECK(writeIndex(legacy(0, 0)) >= 0);
}

// SMCA: the banks at 0xc0002000, each CONFIG's McaX set and the rest kept, before the leftovers are read; where its
// address's low bit is, and whether PADDRV counts, noted.
TEST(mceSetsSmcasMcaX) {
    reset("", ZEN, 16);
    *slot(smca(2, 4)) = 1ull << 8 | 1ull << 11 | 1ull << 5;
    CHECK(mceStartCore(&core));
    for (unsigned bank = 0; bank < 16; bank++) {
        int config = writeIndex(smca(bank, 4));
        REQUIRE(config >= 0);
        CHECK((writtenValues[config] & 1ull << 32) != 0);
        CHECK(config < writeIndex(smca(bank, 0)));
        CHECK(writeIndex(legacy(bank, 0)) == -1);
    }
    CHECK_EQUAL(*slot(smca(2, 4)), 1ull << 32 | 1ull << 8 | 1ull << 11 | 1ull << 5);
    CHECK(core.banks[2].lsbInStatus && core.banks[2].paddrv);
    CHECK(!core.banks[1].lsbInStatus && !core.banks[1].paddrv);
    CHECK(logged("] mce: CPU 0: 16 banks (SMCA), polled every 300 s\n"));
}

// The bootlog: on by default, so an error left from before the reset, uncorrected too, is logged and cleared; off on
// AMD before family 0x11 and Intel before the Core Yonah (family 6 model 0xe), unless mce=bootlog.
TEST(mceLogsLeftoversWithBootlog) {
    reset("", SKYLAKE, CAP_10_BANKS);
    *slot(legacy(3, 1)) = UNCORRECTED | MCI_STATUS_PCC;
    mceStartCore(&core);
    CHECK(core.bootlog);
    CHECK(logged("] mce: [Hardware Error]: CPU 0: Machine Check: 0 Bank 3: b200000000000000\n"));
    CHECK_EQUAL(*slot(legacy(3, 1)), 0u);

    struct MceCpu yonah = SKYLAKE;
    yonah.model = 0xe;
    reset("", yonah, CAP_10_BANKS);
    mceStartCore(&core);
    CHECK(core.bootlog);
    struct MceCpu older = SKYLAKE;
    older.model = 0xd;
    reset("", older, CAP_10_BANKS);
    mceStartCore(&core);
    CHECK(!core.bootlog);
    reset("mce=bootlog", older, CAP_10_BANKS);
    mceStartCore(&core);
    CHECK(core.bootlog);

    struct MceCpu family10 = QEMU64;
    family10.family = 0x10;
    reset("", family10, CAP_10_BANKS);
    *slot(legacy(3, 1)) = CORRECTED;
    mceStartCore(&core);
    CHECK(!core.bootlog);
    CHECK(!logged("Machine Check"));
    CHECK_EQUAL(*slot(legacy(3, 1)), 0u);
    struct MceCpu family11 = QEMU64;
    family11.family = 0x11;
    reset("", family11, CAP_10_BANKS);
    mceStartCore(&core);
    CHECK(core.bootlog);
    reset("mce=nobootlog", SKYLAKE, CAP_10_BANKS);
    mceStartCore(&core);
    CHECK(!core.bootlog);
}

// --- The poll ---

static void started(const char *settings, struct MceCpu cpu, uint64_t cap) {
    reset(settings, cpu, cap);
    mceStartCore(&core);
    seen = (struct Collected){};
    writeCount = 0;
}

// A corrected error: Linux's lines, rate-limited "events logged" first, then the record; the bank cleared.
TEST(mcePollLogsACorrectedError) {
    started("", QEMU64, CAP_10_BANKS);
    *slot(legacy(1, 1)) = CORRECTED;
    CHECK_EQUAL(mcePoll(&core, 0), 1u);
    CHECK_EQUAL(*slot(legacy(1, 1)), 0u);
    CHECK_EQUAL(core.logged, 1u);
    const char *events = strstr(seen.text, "] mce: [Hardware Error]: Machine check events logged\n");
    const char *first =
        strstr(seen.text, "] mce: [Hardware Error]: CPU 0: Machine Check: 0 Bank 1: 9000000000000000\n");
    REQUIRE(events != nullptr && first != nullptr);
    CHECK(events < first);
    CHECK(logged("] mce: [Hardware Error]: TSC 0 \n"));
    CHECK(logged("] mce: [Hardware Error]: PROCESSOR 2:60fb1 TIME 0 SOCKET 0 APIC 0 microcode 1000065\n"));
    CHECK(!logged("mcelog"));
    CHECK_EQUAL(mcePoll(&core, 0), 0u);
}

// An empty bank is not written; a bank whose CTL is 0 not even read.
TEST(mcePollSkipsEmptyBanks) {
    started("", QEMU64, CAP_10_BANKS);
    CHECK_EQUAL(mcePoll(&core, 0), 0u);
    CHECK_EQUAL(writeCount, 0u);
    core.banks[5].ctl = 0;
    *slot(legacy(5, 1)) = CORRECTED;
    CHECK_EQUAL(mcePoll(&core, 0), 0u);
    CHECK_EQUAL(*slot(legacy(5, 1)), CORRECTED);
}

// Without SER, an uncorrected error is left for the #MC; with SER, Linux's ser_should_log_poll_error: one not
// enabled, or an uncorrected one needing no action (no PCC, no S: UCNA) is logged, an action-optional one (S) left.
TEST(mcePollLeavesUncorrectedErrors) {
    started("", SKYLAKE, 10 | 1ull << 8);
    *slot(legacy(2, 1)) = UNCORRECTED;
    CHECK_EQUAL(mcePoll(&core, 0), 0u);
    CHECK_EQUAL(*slot(legacy(2, 1)), UNCORRECTED);
    CHECK_EQUAL(mcePoll(&core, MCE_POLL_UC), 1u);
    CHECK_EQUAL(*slot(legacy(2, 1)), 0u);

    started("", SKYLAKE, CAP_10_BANKS);
    *slot(legacy(2, 1)) = UNCORRECTED;
    *slot(legacy(3, 1)) = UNCORRECTED | MCI_STATUS_S;
    *slot(legacy(4, 1)) = (UNCORRECTED | MCI_STATUS_S) & ~MCI_STATUS_EN;
    CHECK_EQUAL(mcePoll(&core, 0), 2u);
    CHECK_EQUAL(*slot(legacy(2, 1)), 0u);
    CHECK_EQUAL(*slot(legacy(3, 1)), UNCORRECTED | MCI_STATUS_S);
    CHECK_EQUAL(*slot(legacy(4, 1)), 0u);
}

// MISC and ADDR read when their bits say so; with SER, the address's bits below MISC's low bit cleared. Intel's hint
// to mcelog after the record.
TEST(mcePollReadsTheAddress) {
    started("", SKYLAKE, CAP_10_BANKS);
    *slot(legacy(1, 1)) = CORRECTED | MCI_STATUS_MISCV | MCI_STATUS_ADDRV;
    *slot(legacy(1, 3)) = 0x86;
    *slot(legacy(1, 2)) = 0x12345fff;
    CHECK_EQUAL(mcePoll(&core, 0), 1u);
    CHECK(logged("] mce: [Hardware Error]: TSC 0 ADDR 12345fc0 MISC 86 \n"));
    CHECK(logged("] mce: [Hardware Error]: PROCESSOR 0:506e3 TIME 0 SOCKET 0 APIC 0 microcode f0\n"));
    CHECK(logged("] mce: [Hardware Error]: Run the above through 'mcelog --ascii'\n"));
}

// SMCA: anything valid is logged (Linux's smca_should_log_poll_error), with IPID, and SYND when SYNDV; an address's
// low bit from STATUS (bits 29-24) or from ADDR's top (61-56).
TEST(mcePollReadsSmcasRegisters) {
    started("", ZEN, 16);
    *slot(smca(0, 1)) = UNCORRECTED | MCI_STATUS_ADDRV | MCI_STATUS_SYNDV;
    *slot(smca(0, 2)) = 6ull << 56 | 0x1234567;
    *slot(smca(0, 5)) = 0x1000b000000000;
    *slot(smca(0, 6)) = 0x5a;
    *slot(smca(0, 0xe)) = 0x11;
    *slot(smca(0, 0xf)) = 0x22;
    CHECK_EQUAL(mcePoll(&core, 0), 1u);
    CHECK(logged("] mce: [Hardware Error]: TSC 0 ADDR 1234540 SYND 5a SYND1 11 SYND2 22 IPID 1000b000000000 \n"));
    CHECK(logged("] mce: [Hardware Error]: PROCESSOR 2:a20f10 TIME 0 SOCKET 0 APIC 0 microcode a201016\n"));
    CHECK_EQUAL(*slot(smca(0, 1)), 0u);

    core.banks[1].lsbInStatus = true;
    *slot(smca(1, 1)) = CORRECTED | MCI_STATUS_ADDRV | 12ull << 24;
    *slot(smca(1, 2)) = 0xff00'0000'0000'1fff;
    CHECK_EQUAL(mcePoll(&core, 0), 1u);
    CHECK(logged("] mce: [Hardware Error]: TSC 0 ADDR 100000000001000 \n"));
}

// SMCA's deferred error, valid only in DESTAT: logged from DESTAT and DEADDR, DESTAT cleared, STATUS left.
TEST(mcePollReadsSmcasDeferredError) {
    started("", ZEN, 16);
    uint64_t deferred = 1ull << 63 | MCI_STATUS_DEFERRED | MCI_STATUS_ADDRV;
    *slot(smca(3, 1)) = MCI_STATUS_DEFERRED;
    *slot(smca(3, 8)) = deferred;
    *slot(smca(3, 9)) = 0xabc000;
    *slot(smca(3, 2)) = 0x999;
    CHECK_EQUAL(mcePoll(&core, 0), 1u);
    CHECK(logged("] mce: [Hardware Error]: CPU 0: Machine Check: 0 Bank 3: 8400100000000000\n"));
    CHECK(logged("ADDR abc000 "));
    CHECK_EQUAL(*slot(smca(3, 8)), 0u);
    CHECK_EQUAL(*slot(smca(3, 1)), MCI_STATUS_DEFERRED);
}

// mce=dont_log_ce: an error without a usable address cleared, not logged. Usable on Intel: MISC valid, a physical
// address (mode 2) at most a page fine; on AMD: poison, or SMCA's PADDRV where the bank has it, or legacy bank 4's
// DRAM ECC (extended code 8).
TEST(mceDontLogCeLogsOnlyUsableAddresses) {
    started("mce=dont_log_ce", SKYLAKE, CAP_10_BANKS);
    *slot(legacy(1, 1)) = CORRECTED | MCI_STATUS_ADDRV;
    *slot(legacy(2, 1)) = CORRECTED | MCI_STATUS_ADDRV | MCI_STATUS_MISCV;
    *slot(legacy(2, 3)) = 2 << 6 | 12;
    *slot(legacy(3, 1)) = CORRECTED | MCI_STATUS_ADDRV | MCI_STATUS_MISCV;
    *slot(legacy(3, 3)) = 2 << 6 | 13;
    CHECK_EQUAL(mcePoll(&core, 0), 1u);
    CHECK(logged(" Bank 2: "));
    CHECK_EQUAL(*slot(legacy(1, 1)), 0u);
    CHECK_EQUAL(*slot(legacy(3, 1)), 0u);

    started("mce=dont_log_ce", QEMU64, CAP_10_BANKS);
    *slot(legacy(4, 1)) = CORRECTED | MCI_STATUS_ADDRV | 8ull << 16;
    *slot(legacy(3, 1)) = CORRECTED | MCI_STATUS_ADDRV | 8ull << 16;
    *slot(legacy(5, 1)) = CORRECTED | MCI_STATUS_ADDRV | MCI_STATUS_POISON;
    CHECK_EQUAL(mcePoll(&core, 0), 2u);
    CHECK(logged(" Bank 4: ") && logged(" Bank 5: ") && !logged(" Bank 3: "));

    started("mce=dont_log_ce", ZEN, 16);
    core.banks[1].paddrv = true;
    *slot(smca(1, 1)) = CORRECTED | MCI_STATUS_ADDRV | MCI_STATUS_PADDRV;
    *slot(smca(2, 1)) = CORRECTED | MCI_STATUS_ADDRV | MCI_STATUS_PADDRV;
    core.banks[3].paddrv = true;
    *slot(smca(3, 1)) = CORRECTED | MCI_STATUS_ADDRV | MCI_STATUS_POISON;
    CHECK_EQUAL(mcePoll(&core, 0), 1u);
    CHECK(logged(" Bank 1: ") && !logged(" Bank 2: ") && !logged(" Bank 3: "));
}

// "Machine check events logged" at most twice a minute (Linux's mce_notify_irq); every record printed.
TEST(mceEventsLoggedIsRateLimited) {
    started("", QEMU64, CAP_10_BANKS);
    for (unsigned bank = 0; bank < 3; bank++) {
        *slot(legacy(bank, 1)) = CORRECTED;
    }
    CHECK_EQUAL(mcePoll(&core, 0), 3u);
    CHECK_EQUAL(timesLogged("Machine check events logged"), 2u);
    CHECK_EQUAL(timesLogged("Machine Check: "), 3u);
    now_ns = 61'000'000'000;
    *slot(legacy(0, 1)) = CORRECTED;
    mcePoll(&core, 0);
    CHECK(logged("] mce_notify_irq: 1 callbacks suppressed\n"));
    CHECK_EQUAL(timesLogged("Machine check events logged"), 3u);
}

// --- The interval ---

TEST(mceIntervalHalvesAndDoubles) {
    constexpr uint64_t longest = 300'000'000'000;
    CHECK_EQUAL(mceNextInterval(longest, true, longest), longest / 2);
    CHECK_EQUAL(mceNextInterval(15'000'000, true, longest), 10'000'000u);
    CHECK_EQUAL(mceNextInterval(10'000'000, true, longest), 10'000'000u);
    CHECK_EQUAL(mceNextInterval(10'000'000, false, longest), 20'000'000u);
    CHECK_EQUAL(mceNextInterval(200'000'000'000, false, longest), longest);
}

// round_jiffies: down within a quarter second past a whole one, else up; each core 3 ms apart; never into the past.
TEST(mceRoundsTheDeadlineToASecond) {
    CHECK_EQUAL(mceRoundDeadline(10'200'000'000, 0, 0), 10'000'000'000u);
    CHECK_EQUAL(mceRoundDeadline(10'250'000'000, 0, 0), 11'000'000'000u);
    CHECK_EQUAL(mceRoundDeadline(10'900'000'000, 0, 0), 11'000'000'000u);
    CHECK_EQUAL(mceRoundDeadline(10'200'000'000, 0, 2), 9'994'000'000u);
    CHECK_EQUAL(mceRoundDeadline(10'200'000'000, 10'100'000'000, 0), 10'200'000'000u);
}
