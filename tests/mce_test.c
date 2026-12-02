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

// --- The grades (Linux's severity.c) ---

static constexpr uint64_t MCG_RIPV = 1;
static constexpr uint64_t MCG_EIPV = 2;
static constexpr uint64_t MCG_MCIP = 4;
static constexpr uint64_t MCG_GOOD = MCG_RIPV | MCG_EIPV | MCG_MCIP;
// Action required: an uncorrected, signalled data load with its address, as Intel's SER CPUs report one.
static constexpr uint64_t AR_DATA_LOAD =
    UNCORRECTED | MCI_STATUS_S | MCI_STATUS_AR | MCI_STATUS_ADDRV | MCI_STATUS_MISCV | 0x134;
static constexpr uint64_t AR_INSTRUCTION_FETCH = (AR_DATA_LOAD & ~0xffffull) | 0x150;

// The grade of status with mcgStatus, inside an #MC unless polled; why in reason.
static const char *reason;
static enum MceSeverity grade(uint64_t status, uint64_t mcgStatus, enum MceContext context, bool exception) {
    struct MceRecord record = {.status = status, .mcgStatus = mcgStatus, .bank = 1};
    reason = "untouched";
    return mceSeverity(&core, &record, context, exception, &reason);
}

// CS's ring says user; the kernel unless RIP is both restartable and the culprit and in recoverable code.
TEST(mceErrorContextFollowsLinux) {
    struct MceRecord record = {.mcgStatus = MCG_GOOD, .cs = 0x33};
    CHECK_EQUAL(mceErrorContext(&record, true), MCE_IN_USER);
    record.cs = 0x10;
    CHECK_EQUAL(mceErrorContext(&record, false), MCE_IN_KERNEL);
    CHECK_EQUAL(mceErrorContext(&record, true), MCE_IN_KERNEL_RECOV);
    record.mcgStatus = MCG_RIPV | MCG_MCIP;
    CHECK_EQUAL(mceErrorContext(&record, true), MCE_IN_KERNEL);
}

// Intel's table, first match wins: the rules before the SER ones, then those needing SER.
TEST(mceGradesIntelsRules) {
    started("", SKYLAKE, CAP_10_BANKS);
    CHECK_EQUAL(grade(CORRECTED & ~MCI_STATUS_VAL, MCG_GOOD, MCE_IN_KERNEL, true), MCE_NO_SEVERITY);
    CHECK_EQUAL(reason, "Invalid");
    CHECK_EQUAL(grade(UNCORRECTED & ~MCI_STATUS_EN, MCG_GOOD, MCE_IN_KERNEL, true), MCE_NO_SEVERITY);
    CHECK_EQUAL(reason, "Not enabled");
    CHECK_EQUAL(grade(UNCORRECTED | MCI_STATUS_PCC, MCG_GOOD, MCE_IN_KERNEL, true), MCE_PANIC_SEVERITY);
    CHECK_EQUAL(reason, "Processor context corrupt");
    CHECK_EQUAL(grade(UNCORRECTED, MCG_RIPV | MCG_EIPV, MCE_IN_KERNEL, true), MCE_PANIC_SEVERITY);
    CHECK_EQUAL(reason, "MCIP not set in MCA handler");
    CHECK_EQUAL(grade(UNCORRECTED, MCG_MCIP, MCE_IN_KERNEL, true), MCE_PANIC_SEVERITY);
    CHECK_EQUAL(reason, "Neither restart nor error IP");
    CHECK_EQUAL(grade(CORRECTED, MCG_EIPV | MCG_MCIP, MCE_IN_KERNEL, true), MCE_PANIC_SEVERITY);
    CHECK_EQUAL(reason, "In kernel and no restart IP");
    // Outside an #MC, MCIP and the IPs do not count.
    CHECK_EQUAL(grade(UNCORRECTED | MCI_STATUS_S, 0, MCE_IN_KERNEL, false), MCE_SOME_SEVERITY);
    CHECK_EQUAL(reason, "Action optional: unknown MCACOD");

    CHECK_EQUAL(grade(CORRECTED, MCG_GOOD, MCE_IN_KERNEL, true), MCE_KEEP_SEVERITY);
    CHECK_EQUAL(reason, "Non signaled machine check");
    CHECK_EQUAL(grade(UNCORRECTED | MCI_STATUS_S | 0x10c3, MCG_GOOD, MCE_IN_KERNEL, true), MCE_AO_SEVERITY);
    CHECK_EQUAL(reason, "Action optional: memory scrubbing error");
    CHECK_EQUAL(grade(UNCORRECTED | MCI_STATUS_S | 0x17a, MCG_GOOD, MCE_IN_KERNEL, true), MCE_AO_SEVERITY);
    CHECK_EQUAL(reason, "Action optional: last level cache writeback error");
    CHECK_EQUAL(grade(UNCORRECTED | MCI_STATUS_OVER, MCG_GOOD, MCE_IN_KERNEL, true), MCE_UCNA_SEVERITY);
    CHECK_EQUAL(reason, "Uncorrected no action required");
    CHECK_EQUAL(grade(UNCORRECTED | MCI_STATUS_AR, MCG_GOOD, MCE_IN_KERNEL, true), MCE_PANIC_SEVERITY);
    CHECK_EQUAL(reason, "Illegal combination (UCNA with AR=1)");
    CHECK_EQUAL(grade(AR_DATA_LOAD | MCI_STATUS_OVER, MCG_GOOD, MCE_IN_USER, true), MCE_PANIC_SEVERITY);
    CHECK_EQUAL(reason, "Action required with lost events");
    CHECK_EQUAL(grade(AR_DATA_LOAD, MCG_RIPV | MCG_MCIP, MCE_IN_USER, true), MCE_KEEP_SEVERITY);
    CHECK_EQUAL(reason, "Action required but unaffected thread is continuable");
    CHECK_EQUAL(grade(AR_DATA_LOAD, MCG_GOOD, MCE_IN_KERNEL_RECOV, true), MCE_AR_SEVERITY);
    CHECK_EQUAL(reason, "Action required: data load in error recoverable area of kernel");
    CHECK_EQUAL(grade(AR_DATA_LOAD, MCG_GOOD, MCE_IN_USER, true), MCE_AR_SEVERITY);
    CHECK_EQUAL(reason, "Action required: data load error in a user process");
    CHECK_EQUAL(grade(AR_INSTRUCTION_FETCH, MCG_GOOD, MCE_IN_USER, true), MCE_AR_SEVERITY);
    CHECK_EQUAL(reason, "Action required: instruction fetch error in a user process");
    CHECK_EQUAL(grade(AR_DATA_LOAD, MCG_GOOD, MCE_IN_KERNEL, true), MCE_PANIC_SEVERITY);
    CHECK_EQUAL(reason, "Data load in unrecoverable area of kernel");
    CHECK_EQUAL(grade(AR_INSTRUCTION_FETCH, MCG_GOOD, MCE_IN_KERNEL, true), MCE_PANIC_SEVERITY);
    CHECK_EQUAL(reason, "Instruction fetch error in kernel");
    CHECK_EQUAL(grade(UNCORRECTED | MCI_STATUS_S | MCI_STATUS_AR, MCG_GOOD, MCE_IN_USER, true), MCE_PANIC_SEVERITY);
    CHECK_EQUAL(reason, "Action required: unknown MCACOD");
    CHECK_EQUAL(grade(UNCORRECTED | MCI_STATUS_S | MCI_STATUS_OVER, MCG_GOOD, MCE_IN_KERNEL, true), MCE_SOME_SEVERITY);
    CHECK_EQUAL(reason, "Action optional with lost events");
}

// Without SER: corrected kept; uncorrected overflowed or in the kernel panics, in user code is UC.
TEST(mceGradesIntelWithoutSer) {
    started("", SKYLAKE, 10 | 1ull << 8);
    CHECK_EQUAL(grade(CORRECTED, MCG_GOOD, MCE_IN_KERNEL, true), MCE_KEEP_SEVERITY);
    CHECK_EQUAL(reason, "Corrected error");
    CHECK_EQUAL(grade(UNCORRECTED | MCI_STATUS_OVER, MCG_GOOD, MCE_IN_USER, true), MCE_PANIC_SEVERITY);
    CHECK_EQUAL(reason, "Overflowed uncorrected");
    CHECK_EQUAL(grade(UNCORRECTED, MCG_GOOD, MCE_IN_KERNEL, true), MCE_PANIC_SEVERITY);
    CHECK_EQUAL(reason, "Uncorrected in kernel");
    CHECK_EQUAL(grade(UNCORRECTED, MCG_GOOD, MCE_IN_USER, true), MCE_UC_SEVERITY);
    CHECK_EQUAL(reason, "Uncorrected");
}

// Skylake-X's patrol scrub signature, through CMCI: action optional from stepping 4 in banks 13-18 only.
TEST(mceGradesSkylakeXsPatrolScrub) {
    struct MceCpu skylakeX = SKYLAKE;
    skylakeX.model = 0x55;
    skylakeX.stepping = 4;
    started("", skylakeX, 20 | 1ull << 8 | 1ull << 24);
    struct MceRecord record = {
        .status = CORRECTED | MCI_STATUS_ADDRV | MCI_STATUS_MISCV | 0x001000c5, .mcgStatus = 0, .bank = 13};
    CHECK_EQUAL(mceSeverity(&core, &record, MCE_IN_KERNEL, false, &reason), MCE_AO_SEVERITY);
    CHECK_EQUAL(reason, "Uncorrected Patrol Scrub Error");
    record.bank = 12;
    CHECK_EQUAL(mceSeverity(&core, &record, MCE_IN_KERNEL, false, &reason), MCE_KEEP_SEVERITY);
    record.bank = 18;
    CHECK_EQUAL(mceSeverity(&core, &record, MCE_IN_KERNEL, false, &reason), MCE_AO_SEVERITY);
    core.cpu.stepping = 3;
    CHECK_EQUAL(mceSeverity(&core, &record, MCE_IN_KERNEL, false, &reason), MCE_KEEP_SEVERITY);
    core.cpu = SKYLAKE;
    CHECK_EQUAL(mceSeverity(&core, &record, MCE_IN_KERNEL, false, &reason), MCE_KEEP_SEVERITY);
}

// AMD's checks: PCC, deferred, corrected; then without overflow recovery or SUCCOR every uncorrected error panics;
// with them, only one in the kernel. A reason only for a panic.
TEST(mceGradesAmdsWay) {
    started("", QEMU64, CAP_10_BANKS);
    CHECK_EQUAL(grade(UNCORRECTED | MCI_STATUS_PCC, MCG_GOOD, MCE_IN_USER, true), MCE_PANIC_SEVERITY);
    CHECK_EQUAL(reason, "Processor Context Corrupt");
    CHECK_EQUAL(grade(UNCORRECTED | MCI_STATUS_DEFERRED, MCG_GOOD, MCE_IN_KERNEL, true), MCE_DEFERRED_SEVERITY);
    CHECK_EQUAL(reason, "untouched");
    CHECK_EQUAL(grade(CORRECTED, MCG_GOOD, MCE_IN_KERNEL, true), MCE_KEEP_SEVERITY);
    CHECK_EQUAL(grade(UNCORRECTED | MCI_STATUS_OVER, MCG_GOOD, MCE_IN_USER, true), MCE_PANIC_SEVERITY);
    CHECK_EQUAL(reason, "Overflowed uncorrected error without MCA Overflow Recovery");
    CHECK_EQUAL(grade(UNCORRECTED, MCG_GOOD, MCE_IN_USER, true), MCE_PANIC_SEVERITY);
    CHECK_EQUAL(reason, "Uncorrected error without MCA Recovery");

    struct MceCpu zen = ZEN;
    zen.overflowRecovery = true;
    zen.succor = true;
    started("", zen, 16 | 1ull << 8);
    CHECK_EQUAL(grade(UNCORRECTED | MCI_STATUS_OVER, MCG_GOOD, MCE_IN_KERNEL, true), MCE_PANIC_SEVERITY);
    CHECK_EQUAL(reason, "Uncorrected unrecoverable error in kernel context");
    CHECK_EQUAL(grade(UNCORRECTED | MCI_STATUS_OVER, MCG_GOOD, MCE_IN_USER, true), MCE_AR_SEVERITY);
    CHECK_EQUAL(grade(UNCORRECTED, MCG_GOOD, MCE_IN_KERNEL_RECOV, true), MCE_AR_SEVERITY);
    CHECK_EQUAL(reason, "untouched");
}

// --- The #MC (Linux's do_machine_check) ---

static struct McePanic verdict;
static bool handled(uint64_t mcgStatus, uint16_t cs) {
    *slot(0x17a) = mcgStatus;
    struct MceRegisters registers = {.ip = 0xffffffff80001234, .cs = cs, .tsc = 0x1000};
    verdict = (struct McePanic){};
    return mceHandle(&core, &registers, &verdict);
}

// AMD's #MC is the core's own: a fatal bank panics at once, the banks and MCG_STATUS untouched for the firmware.
TEST(mceFatalLocalMachineCheckPanics) {
    started("", QEMU64, CAP_10_BANKS);
    *slot(legacy(3, 1)) = UNCORRECTED | MCI_STATUS_PCC | MCI_STATUS_ADDRV;
    *slot(legacy(3, 2)) = 0x5000;
    CHECK(!handled(MCG_RIPV | MCG_MCIP, 0x10));
    CHECK_EQUAL(verdict.message, "Fatal local machine check");
    CHECK_EQUAL(verdict.reason, "Processor Context Corrupt");
    CHECK(verdict.hasFinal);
    CHECK_EQUAL(verdict.final.bank, 3u);
    CHECK_EQUAL(verdict.final.addr, 0x5000u);
    CHECK_EQUAL(writeCount, 0u);
    CHECK_EQUAL(core.exceptions, 1u);
}

// A survivable #MC: the signalled error queued and its bank cleared; a corrected one left for the poll; MCIP cleared
// last; the record printed only by the drain, with " Exception" and the RIP line.
TEST(mceSurvivableMachineCheckClearsMcip) {
    started("", SKYLAKE, CAP_10_BANKS);
    *slot(legacy(2, 1)) = UNCORRECTED | MCI_STATUS_S;
    *slot(legacy(4, 1)) = CORRECTED;
    CHECK(handled(MCG_GOOD, 0x10));
    CHECK_EQUAL(*slot(legacy(2, 1)), 0u);
    CHECK_EQUAL(*slot(legacy(4, 1)), CORRECTED);
    REQUIRE(writeCount > 0);
    CHECK_EQUAL(written[writeCount - 1], 0x17au);
    CHECK_EQUAL(*slot(0x17a), 0u);
    CHECK(!logged("Machine Check"));
    CHECK(mcePending(&core));
    mceDrain(&core);
    CHECK(!mcePending(&core));
    CHECK(logged("] mce: [Hardware Error]: Machine check events logged\n"));
    CHECK(logged("] mce: [Hardware Error]: CPU 0: Machine Check Exception: 7 Bank 2: b100000000000000\n"));
    CHECK(logged("] mce: [Hardware Error]: RIP 10:<ffffffff80001234> \n"));
    CHECK(logged("] mce: [Hardware Error]: TSC 1000 \n"));
    CHECK_EQUAL(core.logged, 1u);
}

// Errors the #MC grades kept or deferred are the poll's (or CMCI's): neither queued nor cleared, though signalled.
TEST(mceLeavesKeptErrorsForThePoll) {
    started("", SKYLAKE, CAP_10_BANKS);
    *slot(legacy(2, 1)) = AR_DATA_LOAD;
    // Not signalled (no S, with SER): not this #MC's, even though graded "Not enabled", which would be cleared.
    *slot(legacy(6, 1)) = UNCORRECTED & ~MCI_STATUS_EN;
    CHECK(handled(MCG_RIPV | MCG_MCIP | MCG_STATUS_LMCES, 0x10));
    CHECK_EQUAL(*slot(legacy(2, 1)), AR_DATA_LOAD);
    CHECK_EQUAL(*slot(legacy(6, 1)), UNCORRECTED & ~MCI_STATUS_EN);
    CHECK(!mcePending(&core));

    started("", QEMU64, CAP_10_BANKS);
    *slot(legacy(5, 1)) = UNCORRECTED | MCI_STATUS_S | MCI_STATUS_DEFERRED;
    CHECK(handled(MCG_GOOD, 0x10));
    CHECK_EQUAL(*slot(legacy(5, 1)), UNCORRECTED | MCI_STATUS_S | MCI_STATUS_DEFERRED);
    CHECK(!mcePending(&core));
    CHECK_EQUAL(*slot(0x17a), 0u);
}

// Without EIPV RIP is not the culprit: !INEXACT!; in the kernel's code it is named, as Linux's %pS.
TEST(mceRipLineNamesTheSymbol) {
    static struct Symbol symbols[1];
    static char names[16];
    static struct SymbolTable table;
    symbolsInit(&table, symbols, 1, names, sizeof(names));
    symbolsAdd(&table, 0xffffffff80001200, 0x100, SYMBOL_FUNCTION, "copyPage", 8);
    symbolsFinish(&table);
    started("", SKYLAKE, CAP_10_BANKS);
    core.symbols = &table;
    *slot(legacy(2, 1)) = UNCORRECTED | MCI_STATUS_S;
    CHECK(handled(MCG_RIPV | MCG_MCIP, 0x10));
    mceDrain(&core);
    CHECK(logged("] mce: [Hardware Error]: RIP !INEXACT! 10:<ffffffff80001234> {copyPage+0x34/0x100}\n"));
}

// Intel's broadcast #MC, decided as Linux's Monarch with one core: a fatal error panics after the scan; nothing found
// is an unknown source. AMD's local #MC with nothing found goes on.
TEST(mceBroadcastMachineCheckReigns) {
    started("", SKYLAKE, CAP_10_BANKS);
    *slot(legacy(1, 1)) = UNCORRECTED | MCI_STATUS_S | MCI_STATUS_PCC;
    CHECK(!handled(MCG_GOOD, 0x10));
    CHECK_EQUAL(verdict.message, "Fatal machine check");
    CHECK_EQUAL(verdict.reason, "Processor context corrupt");
    CHECK_EQUAL(verdict.final.bank, 1u);
    CHECK_EQUAL(*slot(legacy(1, 1)), UNCORRECTED | MCI_STATUS_S | MCI_STATUS_PCC);

    started("", SKYLAKE, CAP_10_BANKS);
    CHECK(!handled(MCG_GOOD, 0x10));
    CHECK_EQUAL(verdict.message, "Fatal machine check from unknown source");
    CHECK(!verdict.hasFinal);

    started("", SKYLAKE, CAP_10_BANKS);
    *slot(legacy(1, 1)) = UNCORRECTED | MCI_STATUS_S | MCI_STATUS_PCC;
    CHECK(!handled(MCG_GOOD | MCG_STATUS_LMCES, 0x10));
    CHECK_EQUAL(verdict.message, "Fatal local machine check");

    started("", QEMU64, CAP_10_BANKS);
    CHECK(handled(MCG_GOOD, 0x10));
    CHECK_EQUAL(*slot(0x17a), 0u);
}

// An action-required error in the kernel: Linux's table panics, at the first look.
TEST(mceKernelDataLoadPanics) {
    started("", SKYLAKE, CAP_10_BANKS);
    *slot(legacy(2, 1)) = AR_DATA_LOAD;
    CHECK(!handled(MCG_GOOD | MCG_STATUS_LMCES, 0x10));
    CHECK_EQUAL(verdict.message, "Fatal local machine check");
    CHECK_EQUAL(verdict.reason, "Data load in unrecoverable area of kernel");
}

// An action-required error from user mode: Linux signals the task; until processes exist, a panic.
TEST(mceUserModeErrorPanicsUntilProcesses) {
    started("", SKYLAKE, CAP_10_BANKS);
    *slot(legacy(2, 1)) = AR_DATA_LOAD;
    CHECK(!handled(MCG_GOOD | MCG_STATUS_LMCES, 0x33));
    CHECK_EQUAL(verdict.message, "Machine check in user mode before processes");
}

// Linux's mce_panic: corrected records first, then uncorrected ones but the final, then the final, then why. Only
// the banks up to the fatal one are scanned: Linux's first look stops there, marking the valid banks as it goes.
TEST(mcePanicReportPrintsInLinuxsOrder) {
    started("", SKYLAKE, CAP_10_BANKS);
    *slot(legacy(0, 1)) = UNCORRECTED | MCI_STATUS_S;
    *slot(legacy(1, 1)) = CORRECTED | MCI_STATUS_S;
    *slot(legacy(2, 1)) = UNCORRECTED | MCI_STATUS_S | MCI_STATUS_PCC;
    *slot(legacy(3, 1)) = UNCORRECTED | MCI_STATUS_S;
    CHECK(!handled(MCG_GOOD, 0x10));
    mcePanicReport(&core, &verdict, &log);
    CHECK(!logged("Bank 3:"));
    const char *corrected = strstr(seen.text, "Bank 1: 9100000000000000");
    const char *uncorrected = strstr(seen.text, "Bank 0: b100000000000000");
    const char *final = strstr(seen.text, "Bank 2: b300000000000000");
    const char *why = strstr(seen.text, "] mce: [Hardware Error]: Machine check: Processor context corrupt\n");
    REQUIRE(corrected != nullptr && uncorrected != nullptr && final != nullptr && why != nullptr);
    CHECK(corrected < uncorrected && uncorrected < final && final < why);
    CHECK_EQUAL(timesLogged("Bank 2:"), 1u);
    CHECK(!mcePending(&core));
}

// The pool holds one record a bank; past it records are lost, and the drain says so.
TEST(mcePoolFullLosesRecords) {
    started("", SKYLAKE, CAP_10_BANKS);
    for (unsigned exception = 0; exception < 7; exception++) {
        for (unsigned bank = 0; bank < 10; bank++) {
            *slot(legacy(bank, 1)) = UNCORRECTED | MCI_STATUS_S;
        }
        CHECK(handled(MCG_GOOD, 0x10));
    }
    CHECK_EQUAL(core.lost, 6u);
    mceDrain(&core);
    CHECK_EQUAL(core.logged, 64u);
    CHECK(logged("MCE records pool full!"));
}
