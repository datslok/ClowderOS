// The deferred log (log/deferred.h): lines from an NMI or a machine check wait in a ring of their own until copied.
#include <string.h>

#include "log/deferred.h"
#include "log/log.h"
#include "log_helpers.h"
#include "test.h"

static char kernelStorage[4096];
static struct Log kernel;
static struct Collected seen;
static struct LogConsole console;

static char deferredStorage[1024];
static struct DeferredLog deferred;

static uint64_t now_ns;
static uint64_t fakeClock(void) {
    return now_ns;
}

static void start(void) {
    kernel = (struct Log){.buffer = {.storage = kernelStorage, .size = sizeof(kernelStorage)},
                          .clock_ns = fakeClock,
                          .consoleLevel = LOG_CONSOLE_LEVEL_DEFAULT};
    seen = (struct Collected){};
    console = (struct LogConsole){.write = collectWrite, .context = &seen};
    logAddConsole(&kernel, &console);
    deferredLogInit(&deferred, deferredStorage, sizeof(deferredStorage), &kernel);
    now_ns = 0;
}

// Nothing reaches the kernel's log until the copy, and then each line keeps the time it was written at, not the
// copy's, with its level.
TEST(deferredLinesWaitAndKeepTheirTimes) {
    start();
    now_ns = 5000;
    logWriteTo(deferredLogTarget(&deferred), LOG_EMERG, "Uhhuh. NMI received for unknown reason %02x on CPU %d.", 0x20,
               0);
    now_ns = 7000;
    logWriteTo(deferredLogTarget(&deferred), LOG_DEBUG, "hidden by the console level");
    CHECK(deferredLogPending(&deferred));
    CHECK_EQUAL(seen.length, (size_t)0);
    now_ns = 2'000'000'000;
    deferredLogFlush(&deferred, &kernel);
    CHECK_EQUAL(seen.text, "[    0.000005] Uhhuh. NMI received for unknown reason 20 on CPU 0.\n");
    CHECK(!deferredLogPending(&deferred));
    deferredLogFlush(&deferred, &kernel);
    CHECK_EQUAL(seen.text, "[    0.000005] Uhhuh. NMI received for unknown reason 20 on CPU 0.\n");
}

// An NMI coming in the middle of a copy writes the other ring: its line is neither lost nor torn, and comes with the
// next copy.
static void interruptingWrite(void *context, const char *text, size_t length) {
    collectWrite(context, text, length);
    static bool once;
    if (!once) {
        once = true;
        logWriteTo(deferredLogTarget(&deferred), LOG_EMERG, "written during the copy");
    }
}

TEST(aLineWrittenDuringACopyWaitsForTheNext) {
    start();
    console.write = interruptingWrite;
    logWriteTo(deferredLogTarget(&deferred), LOG_EMERG, "first");
    logWriteTo(deferredLogTarget(&deferred), LOG_EMERG, "second");
    deferredLogFlush(&deferred, &kernel);
    CHECK_EQUAL(seen.text, "[    0.000000] first\n[    0.000000] second\n");
    CHECK(deferredLogPending(&deferred));
    deferredLogFlush(&deferred, &kernel);
    CHECK_EQUAL(seen.text, "[    0.000000] first\n[    0.000000] second\n[    0.000000] written during the copy\n");
}

// A ring that filled lost its oldest lines: the copy says how many, as a console that fell behind does.
TEST(aFullRingsLostLinesAreCounted) {
    start();
    char line[100];
    memset(line, 'x', sizeof(line) - 1);
    line[sizeof(line) - 1] = '\0';
    for (unsigned count = 0; count < 20; count++) {
        logWriteTo(deferredLogTarget(&deferred), LOG_EMERG, "%s", line);
    }
    deferredLogFlush(&deferred, &kernel);
    // Each ring holds 512 bytes, four lines of 99 bytes and an 11-byte header.
    CHECK(strncmp(seen.text, "[    0.000000] ** 16 log lines dropped **\n", 42) == 0);
    size_t kept = 0;
    for (const char *at = seen.text; (at = strstr(at, "xxx\n")) != nullptr; at++) {
        kept++;
    }
    CHECK_EQUAL(kept, (size_t)4);
}

// A panic copies every deferred log first, so an NMI's last words are not lost with it.
TEST(aPanicCopiesEveryDeferredLog) {
    start();
    static char otherStorage[512];
    static struct DeferredLog other;
    deferredLogInit(&other, otherStorage, sizeof(otherStorage), &kernel);
    logWriteTo(deferredLogTarget(&deferred), LOG_EMERG, "from the NMI");
    logWriteTo(deferredLogTarget(&other), LOG_EMERG, "from the machine check");
    deferredLogFlushAll(&kernel);
    CHECK(strstr(seen.text, "] from the NMI\n") != nullptr);
    CHECK(strstr(seen.text, "] from the machine check\n") != nullptr);
    CHECK(!deferredLogPending(&deferred));
    CHECK(!deferredLogPending(&other));
}
