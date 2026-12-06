#include <string.h>

#define LOG_PREFIX "test: "
#include "log/log.h"
#include "log_helpers.h"
#include "test.h"

// Linux's levels and console levels (include/linux/kern_levels.h, include/linux/printk.h).

static char storage[512];
static struct Log log;

static struct Collected screen;
static struct LogConsole console;

static uint64_t fakeTime_ns;
static uint64_t fakeClock(void) {
    return fakeTime_ns;
}

// A fresh log with the screen as its console, Linux's default console level, no clock.
static void startLog(void) {
    memset(storage, 0, sizeof(storage));
    log = (struct Log){.buffer = {.storage = storage, .size = sizeof(storage)},
                       .consoleLevel = LOG_CONSOLE_LEVEL_DEFAULT};
    screen = (struct Collected){0};
    console = (struct LogConsole){.write = collectWrite, .context = &screen};
    logAddConsole(&log, &console);
}

TEST(theLevelsAreLinuxs) {
    CHECK_EQUAL(LOG_EMERG, 0);
    CHECK_EQUAL(LOG_ALERT, 1);
    CHECK_EQUAL(LOG_CRIT, 2);
    CHECK_EQUAL(LOG_ERR, 3);
    CHECK_EQUAL(LOG_WARNING, 4);
    CHECK_EQUAL(LOG_NOTICE, 5);
    CHECK_EQUAL(LOG_INFO, 6);
    CHECK_EQUAL(LOG_DEBUG, 7);
    CHECK_EQUAL(LOG_CONSOLE_LEVEL_DEFAULT, 7);
    CHECK_EQUAL(LOG_CONSOLE_LEVEL_QUIET, 4);
    CHECK_EQUAL(LOG_CONSOLE_LEVEL_DEBUG, 10);
}

// Before there is a clock, the time is 0, as Linux's first lines.
TEST(aLineGetsLinuxsPrefix) {
    startLog();
    logWriteTo(&log, LOG_INFO, "boot: %d regions", 23);
    CHECK_EQUAL(screen.text, "[    0.000000] boot: 23 regions\n");
}

TEST(theTimeComesFromTheClock) {
    startLog();
    log.clock_ns = fakeClock;
    fakeTime_ns = 1000250999;
    logWriteTo(&log, LOG_INFO, "a");
    fakeTime_ns = 123456789000000000;
    logWriteTo(&log, LOG_INFO, "b");
    CHECK_EQUAL(screen.text, "[    1.000250] a\n[123456789.000000] b\n");
}

// Linux prints a line when its level is below the console level: at 7, all but debug.
TEST(linesBelowTheConsoleLevelPrint) {
    startLog();
    logWriteTo(&log, LOG_INFO, "info");
    logWriteTo(&log, LOG_DEBUG, "debug");
    log.consoleLevel = LOG_CONSOLE_LEVEL_QUIET;
    logWriteTo(&log, LOG_WARNING, "warning");
    logWriteTo(&log, LOG_ERR, "error");
    log.consoleLevel = LOG_CONSOLE_LEVEL_DEBUG;
    logWriteTo(&log, LOG_DEBUG, "debug2");
    CHECK_EQUAL(screen.text, "[    0.000000] info\n[    0.000000] error\n[    0.000000] debug2\n");
}

// Every line is kept, printed or not, and a console added later gets them all: the screen console replays the boot.
TEST(aConsoleAddedLaterGetsEveryEarlierLine) {
    startLog();
    logWriteTo(&log, LOG_INFO, "one");
    logWriteTo(&log, LOG_DEBUG, "hidden");
    logWriteTo(&log, LOG_ERR, "two");
    struct Collected later = {0};
    struct LogConsole laterConsole = {.write = collectWrite, .context = &later};
    log.consoleLevel = LOG_CONSOLE_LEVEL_DEBUG;
    logAddConsole(&log, &laterConsole);
    CHECK_EQUAL(later.text, "[    0.000000] one\n[    0.000000] hidden\n[    0.000000] two\n");
    logWriteTo(&log, LOG_INFO, "three");
    CHECK_EQUAL(later.text, "[    0.000000] one\n[    0.000000] hidden\n[    0.000000] two\n[    0.000000] three\n");
    CHECK_EQUAL(screen.text, "[    0.000000] one\n[    0.000000] two\n[    0.000000] three\n");
}

TEST(aRemovedConsoleGetsNoMore) {
    startLog();
    logWriteTo(&log, LOG_INFO, "kept");
    logRemoveConsole(&log, &console);
    logWriteTo(&log, LOG_INFO, "not sent");
    CHECK_EQUAL(screen.text, "[    0.000000] kept\n");
    logRemoveConsole(&log, &console);
}

// The log ends every line itself; a newline the caller wrote is not doubled.
TEST(aTrailingNewlineIsNotDoubled) {
    startLog();
    logWriteTo(&log, LOG_INFO, "done\n");
    logWriteTo(&log, LOG_INFO, "");
    CHECK_EQUAL(screen.text, "[    0.000000] done\n[    0.000000] \n");
}

// As Linux's printk with no level (LOGLEVEL_DEFAULT): a level outside the eight is Linux's default, a warning.
TEST(aLevelOutsideTheEightIsAWarning) {
    startLog();
    log.consoleLevel = LOG_WARNING + 1;
    logWriteTo(&log, -1, "low");
    logWriteTo(&log, 8, "high");
    log.consoleLevel = LOG_WARNING;
    logWriteTo(&log, 99, "hidden");
    CHECK_EQUAL(screen.text, "[    0.000000] low\n[    0.000000] high\n");
}

TEST(aLineTooLongIsCut) {
    startLog();
    static char storageBig[8192];
    log.buffer = (struct LogBuffer){.storage = storageBig, .size = sizeof(storageBig)};
    static char longText[3000];
    memset(longText, 'x', sizeof(longText) - 1);
    longText[sizeof(longText) - 1] = '\0';
    logWriteTo(&log, LOG_INFO, "%s", longText);
    CHECK_EQUAL(screen.length, strlen("[    0.000000] ") + (LOG_LINE_MAX - 1) + 1);
}

TEST(everyConsoleGetsTheLine) {
    startLog();
    struct Collected second = {0};
    struct LogConsole secondConsole = {.write = collectWrite, .context = &second};
    logAddConsole(&log, &secondConsole);
    logWriteTo(&log, LOG_INFO, "both");
    CHECK_EQUAL(screen.text, "[    0.000000] both\n");
    CHECK_EQUAL(second.text, "[    0.000000] both\n");
}

// A console that logs while it writes, as an interrupt handler may: lines it adds mid-line wait for the line in
// hand. How many it adds is set per test.
static int linesToEcho;

static void loggingWrite(void *context, const char *text, size_t length) {
    if (text[0] == '[' && linesToEcho > 0) {
        int count = linesToEcho;
        linesToEcho = 0;
        for (int i = 0; i < count; i++) {
            logWriteTo(&log, LOG_INFO, "echo");
        }
    }
    collectWrite(context, text, length);
}

static void startLoggingConsole(int lines) {
    startLog();
    logRemoveConsole(&log, &console);
    console = (struct LogConsole){.write = loggingWrite, .context = &screen};
    logAddConsole(&log, &console);
    linesToEcho = lines;
}

TEST(aConsoleThatLogsMidLineDoesNotSplitTheLine) {
    startLoggingConsole(1);
    logWriteTo(&log, LOG_INFO, "first");
    CHECK_EQUAL(screen.text, "[    0.000000] first\n[    0.000000] echo\n");
}

// A console before the one that logs gets the new line too: the pass over the consoles repeats.
TEST(consolesBeforeOneThatLogsGetItsLines) {
    startLog();
    struct Collected echoing = {0};
    struct LogConsole echoingConsole = {.write = loggingWrite, .context = &echoing};
    logAddConsole(&log, &echoingConsole);
    linesToEcho = 1;
    logWriteTo(&log, LOG_INFO, "first");
    CHECK_EQUAL(screen.text, "[    0.000000] first\n[    0.000000] echo\n");
    CHECK_EQUAL(echoing.text, "[    0.000000] first\n[    0.000000] echo\n");
}

// A console that falls behind by more than the ring holds says how many lines it missed, as Linux's
// "** N printk messages dropped **", then goes on from the oldest kept.
TEST(aConsoleLeftBehindSaysWhatItMissed) {
    startLoggingConsole(100);
    logWriteTo(&log, LOG_INFO, "first");
    CHECK(strstr(screen.text, "[    0.000000] first\n** ") != nullptr);
    CHECK(strstr(screen.text, " log lines dropped **\n[    0.000000] echo\n") != nullptr);
}

// Added again, a console is moved, not linked twice, and replays the ring once.
TEST(aConsoleAddedTwiceIsListedOnce) {
    startLog();
    logWriteTo(&log, LOG_INFO, "one");
    logAddConsole(&log, &console);
    logWriteTo(&log, LOG_INFO, "two");
    CHECK_EQUAL(screen.text, "[    0.000000] one\n[    0.000000] one\n[    0.000000] two\n");
}

// The macros write to the kernel's log with the file's LOG_PREFIX, as Linux's pr_info with pr_fmt.
TEST(theMacrosWriteToTheKernelLogWithTheFilesPrefix) {
    struct Collected kernelScreen = {0};
    struct LogConsole kernelConsole = {.write = collectWrite, .context = &kernelScreen};
    logAddConsole(&kernelLog, &kernelConsole);
    kernelScreen = (struct Collected){0};
    logInfo("up %d", 1);
    logError("down");
    logDebug("hidden");
    logRemoveConsole(&kernelLog, &kernelConsole);
    CHECK_EQUAL(kernelScreen.text, "[    0.000000] test: up 1\n[    0.000000] test: down\n");
}

// Raw text goes straight to every console, unformatted and not kept: the panic's last resort when the log may be
// what broke.
TEST(rawTextGoesStraightToEveryConsoleAndIsNotKept) {
    startLog();
    struct Collected second = {0};
    struct LogConsole secondConsole = {.write = collectWrite, .context = &second};
    logAddConsole(&log, &secondConsole);
    logWriteRaw(&log, "100%s\n", 6);
    CHECK_EQUAL(screen.text, "100%s\n");
    CHECK_EQUAL(second.text, "100%s\n");
    struct Collected later = {0};
    struct LogConsole laterConsole = {.write = collectWrite, .context = &later};
    logAddConsole(&log, &laterConsole);
    CHECK_EQUAL(later.text, "");
}

// As Linux's console_verbose: from a panic on, every line prints, whatever the console level was.
TEST(afterPanicModeEveryLinePrints) {
    startLog();
    log.consoleLevel = LOG_CONSOLE_LEVEL_QUIET;
    logPanicMode(&log);
    logWriteTo(&log, LOG_DEBUG, "late");
    CHECK_EQUAL(screen.text, "[    0.000000] late\n");
}

// Linux's console_verbose leaves a silent console level, 0, silent.
TEST(panicModeLeavesASilentLogSilent) {
    startLog();
    log.consoleLevel = 0;
    logPanicMode(&log);
    logWriteTo(&log, LOG_EMERG, "unseen");
    CHECK_EQUAL(screen.text, "");
}

// As Linux's console_flush_on_panic: a panic in the middle of a console's line still prints, rather than leaving
// its lines for a flush that never comes back.
TEST(panicModePrintsEvenInTheMiddleOfALine) {
    startLog();
    log.printing = true;
    logPanicMode(&log);
    logWriteTo(&log, LOG_EMERG, "seen");
    CHECK_EQUAL(screen.text, "[    0.000000] seen\n");
}

// A console that colours by level is told each line's level just before it.
static void collectLevel(void *context, int level) {
    struct Collected *collected = context;
    char text[] = {'<', (char)('0' + level), '>'};
    collectWrite(collected, text, sizeof(text));
}

TEST(aConsoleIsToldEachLinesLevelBeforeIt) {
    startLog();
    console.level = collectLevel;
    logWriteTo(&log, LOG_ERR, "a");
    logWriteTo(&log, LOG_INFO, "b");
    CHECK_EQUAL(screen.text, "<3>[    0.000000] a\n<6>[    0.000000] b\n");
}

static int flushes;
static void countFlush(void *context) {
    (void)context;
    flushes++;
}

// A console that batches (the screen) is told once per pass, after the lines it was sent, and not when it was sent
// none; raw text is followed by one too.
TEST(aConsoleIsToldWhenAPassEnds) {
    startLog();
    logWriteTo(&log, LOG_INFO, "one");
    logWriteTo(&log, LOG_INFO, "two");
    struct Collected later = {0};
    struct LogConsole laterConsole = {.write = collectWrite, .flush = countFlush, .context = &later};
    flushes = 0;
    logAddConsole(&log, &laterConsole);
    CHECK_EQUAL(flushes, 1);
    logWriteTo(&log, LOG_INFO, "three");
    CHECK_EQUAL(flushes, 2);
    log.consoleLevel = LOG_CONSOLE_LEVEL_QUIET;
    logWriteTo(&log, LOG_DEBUG, "hidden");
    CHECK_EQUAL(flushes, 2);
    logWriteRaw(&log, "raw\n", 4);
    CHECK_EQUAL(flushes, 3);
}

// The panic screen's replay: every line the ring holds, whatever its level, but those from skipFrom up to skipTo
// (the ASCII cat); each with its level first and its prefix, then one flush. The console is not added to the log.
TEST(aReplayPrintsEveryLineHeldButTheSkippedOnes) {
    startLog();
    logWriteTo(&log, LOG_INFO, "one");
    logWriteTo(&log, LOG_DEBUG, "two");
    logWriteTo(&log, LOG_INFO, "skipped");
    logWriteTo(&log, LOG_ERR, "three");
    struct Collected replayed = {0};
    struct LogConsole replay = {
        .write = collectWrite, .level = collectLevel, .flush = countFlush, .context = &replayed};
    flushes = 0;
    logReplay(&log, &replay, 2, 3);
    CHECK_EQUAL(replayed.text, "<6>[    0.000000] one\n<7>[    0.000000] two\n<3>[    0.000000] three\n");
    CHECK_EQUAL(flushes, 1);
    logWriteTo(&log, LOG_INFO, "four");
    CHECK(strstr(replayed.text, "four") == nullptr);
}

// A program's bytes (write(2) to the console): to every console as they are, in the default colour (LOG_INFO's), each
// console told when they end; not kept, as a tty's output is not in Linux's dmesg.
TEST(aProgramsTextGoesToEveryConsoleUnkept) {
    startLog();
    console.level = collectLevel;
    struct Collected second = {0};
    struct LogConsole secondConsole = {.write = collectWrite, .flush = countFlush, .context = &second};
    logAddConsole(&log, &secondConsole);
    flushes = 0;
    logWriteText(&log, "100%s\nno end", 12);
    CHECK_EQUAL(screen.text, "<6>100%s\nno end");
    CHECK_EQUAL(second.text, "100%s\nno end");
    CHECK_EQUAL(flushes, 1);
    struct Collected later = {0};
    struct LogConsole laterConsole = {.write = collectWrite, .context = &later};
    logAddConsole(&log, &laterConsole);
    CHECK_EQUAL(later.text, "");
}

// Lines kept while another core printed go out before the text, and a line logged during it waits for its end: the
// text takes the consoles as a line does, so neither splits the other.
TEST(aProgramsTextAndTheLogsLinesDoNotSplitEachOther) {
    startLoggingConsole(1);
    log.printing = true;
    logWriteTo(&log, LOG_INFO, "kept");
    log.printing = false;
    linesToEcho = 0;
    logWriteText(&log, "[x]\n", 4);
    CHECK_EQUAL(screen.text, "[    0.000000] kept\n[x]\n");
    linesToEcho = 1;
    logWriteText(&log, "[y]\n", 4);
    CHECK_EQUAL(screen.text, "[    0.000000] kept\n[x]\n[y]\n[    0.000000] echo\n");
}
