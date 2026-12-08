#include "log/font.h"
#include "log/log.h"
#include "log_helpers.h"
#include "mm/address_space.h"
#include "mm/buddy.h"
#include "settings/settings.h"
#include "test.h"
#include "time/kernel_clock.h"
#include "time/kernel_hpet.h"

#include <string.h>

// The kernel's own settings, each from its system's table, set as the command line sets them.

static void ignore(void *context, const char *format, va_list arguments) {
    (void)context;
    (void)format;
    (void)arguments;
}

static const struct SettingsReport QUIET_REPORT = {.error = ignore, .notice = ignore};

static void apply(const struct SettingsTable *table, const char *line) {
    struct SettingsUnknown unknown;
    settingsApply(line, table, 1, &QUIET_REPORT, &unknown);
}

// Linux's stack_guard_gap= in pages (mm/mmap.c), and its vm.mmap_min_addr sysctl by the command line's sysctl. form
// (5.8 on), any size; vm.max_map_count the same way; the defaults 1 MiB, 64 KiB and 65530.
TEST(addressSpacesTakeLinuxsGapLowestAddressAndMapCount) {
    CHECK_EQUAL(addressSpaceStackGuardGap(), 256u * 4096);
    CHECK_EQUAL(addressSpaceMmapMinAddress(), 0x10000u);
    CHECK_EQUAL(addressSpaceMaxMapCount(), 65530u);
    apply(&addressSpaceSettings, "stack_guard_gap=1 sysctl.vm.mmap_min_addr=4K sysctl.vm.max_map_count=1048576");
    CHECK_EQUAL(addressSpaceStackGuardGap(), 4096u);
    CHECK_EQUAL(addressSpaceMmapMinAddress(), 4096u);
    CHECK_EQUAL(addressSpaceMaxMapCount(), 1048576u);
    apply(&addressSpaceSettings, "stack_guard_gap=256 sysctl.vm.mmap_min_addr=65536 sysctl.vm.max_map_count=65530");
    CHECK_EQUAL(addressSpaceStackGuardGap(), 256u * 4096);
    CHECK_EQUAL(addressSpaceMmapMinAddress(), 0x10000u);
    CHECK_EQUAL(addressSpaceMaxMapCount(), 65530u);
}

TEST(addressSpacesTakeLinuxsIgnoreRlimitData) {
    CHECK(!addressSpaceIgnoreDataLimit());
    apply(&addressSpaceSettings, "ignore_rlimit_data");
    CHECK(addressSpaceIgnoreDataLimit());
    apply(&addressSpaceSettings, "ignore_rlimit_data=0");
    CHECK(!addressSpaceIgnoreDataLimit());
}

// Linux's loglevel= takes any number (get_option); quiet is 4 (CONSOLE_LOGLEVEL_QUIET), debug 10
// (CONSOLE_LOGLEVEL_DEBUG); the last one wins.
TEST(theLogTakesLinuxsLevelSettings) {
    int before = kernelLog.consoleLevel;
    apply(&logSettings, "loglevel=3");
    CHECK_EQUAL(kernelLog.consoleLevel, 3);
    apply(&logSettings, "quiet");
    CHECK_EQUAL(kernelLog.consoleLevel, LOG_CONSOLE_LEVEL_QUIET);
    apply(&logSettings, "debug");
    CHECK_EQUAL(kernelLog.consoleLevel, LOG_CONSOLE_LEVEL_DEBUG);
    apply(&logSettings, "quiet loglevel=-1");
    CHECK_EQUAL(kernelLog.consoleLevel, -1);
    apply(&logSettings, "loglevel=abc");
    CHECK_EQUAL(kernelLog.consoleLevel, -1);
    kernelLog.consoleLevel = before;
}

// ignore_loglevel: "print /all/ kernel messages to the console", whatever the level, even 0.
TEST(ignoringTheLevelPrintsEveryLine) {
    apply(&logSettings, "ignore_loglevel");
    CHECK_EQUAL(kernelLog.ignoreLevel, true);
    kernelLog.ignoreLevel = false;
    static char storage[512];
    struct Log log = {.buffer = {.storage = storage, .size = sizeof(storage)}, .consoleLevel = 0, .ignoreLevel = true};
    struct Collected screen = {};
    struct LogConsole console = {.write = collectWrite, .context = &screen};
    logAddConsole(&log, &console);
    logWriteTo(&log, LOG_DEBUG, "seen");
    CHECK_EQUAL(screen.text, "[    0.000000] seen\n");
}

// console.font= picks a font whatever the screen; auto, the default, leaves it to Linux's rule.
TEST(theConsolesFontCanBeChosen) {
    apply(&fontSettings, "console.font=8x16");
    CHECK_EQUAL(fontForScreen(3440, 1440), &font8x16);
    apply(&fontSettings, "console.font=16x32");
    CHECK_EQUAL(fontForScreen(1280, 800), &font16x32);
    apply(&fontSettings, "console.font=auto");
    CHECK_EQUAL(fontForScreen(1280, 800), &font8x16);
    CHECK_EQUAL(fontForScreen(3440, 1440), &font16x32);
}

// Linux's init_on_alloc= takes a boolean; on by default here (Linux's CONFIG_INIT_ON_ALLOC_DEFAULT_ON).
TEST(initOnAllocIsOnUnlessTurnedOff) {
    CHECK(buddyInitOnAlloc());
    apply(&buddySettings, "init_on_alloc=0");
    CHECK(!buddyInitOnAlloc());
    apply(&buddySettings, "init_on_alloc=1");
    CHECK(buddyInitOnAlloc());
}

// 0 by default: Linux's sizes from each pool and the cores (mm/buddy.h); a number past a block is refused.
TEST(theCachesNumbersCanBeSet) {
    CHECK_EQUAL(buddyCacheBatch(), 0u);
    CHECK_EQUAL(buddyCacheHigh(), 0u);
    apply(&buddySettings, "pcp_batch=31 pcp_high=124");
    CHECK_EQUAL(buddyCacheBatch(), 31u);
    CHECK_EQUAL(buddyCacheHigh(), 124u);
    apply(&buddySettings, "pcp_batch=1025");
    CHECK_EQUAL(buddyCacheBatch(), 31u);
    apply(&buddySettings, "pcp_batch=0 pcp_high=0");
    CHECK_EQUAL(buddyCacheBatch(), 0u);
    CHECK_EQUAL(buddyCacheHigh(), 0u);
}

TEST(theKernelsTablesNameEachSettingOnce) {
    const struct SettingsTable tables[] = {logSettings, fontSettings, buddySettings, clockSettings, hpetSettings};
    CHECK_EQUAL(settingsCheckTables(tables, 5), 0);
}

static int errorCount;

static void countError(void *, const char *, va_list) {
    errorCount++;
}

// Linux's hpet_setup: disable and force, comma-separated; here a word it does not know is refused (verbose too).
TEST(hpetTakesLinuxsWords) {
    const struct SettingsReport counting = {.error = countError, .notice = ignore};
    struct SettingsUnknown unknown;
    const char *const taken[] = {"hpet=disable", "hpet=force", "hpet=disable,force", "nohpet"};
    for (size_t i = 0; i < sizeof(taken) / sizeof(taken[0]); i++) {
        errorCount = 0;
        settingsApply(taken[i], &hpetSettings, 1, &counting, &unknown);
        CHECK_EQUAL(errorCount, 0);
    }
    const char *const refused[] = {"hpet=verbose", "hpet=forced", "hpet=force,off"};
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
        errorCount = 0;
        settingsApply(refused[i], &hpetSettings, 1, &counting, &unknown);
        CHECK_EQUAL(errorCount, 1);
    }
}
