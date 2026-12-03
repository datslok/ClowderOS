// The deferred log (log/deferred.h): lines from an NMI or a machine check wait in a ring of their own until copied,
// by their own core or by another (an NMI backtrace's requester, a panic).
#include <string.h>

#include "log/deferred.h"
#include "log/log.h"
#include "log_helpers.h"
#include "test.h"
#include "thread_helpers.h"

static char kernelStorage[4096];
static struct Log kernel;
static struct Collected seen;
static struct LogConsole console;

static char deferredStorage[1024];
static struct DeferredLog deferred;

static uint64_t now_ns;
// How far the clock moves each time it is read: 0 holds it still.
static uint64_t step_ns;
static uint64_t fakeClock(void) {
    now_ns += step_ns;
    return now_ns;
}

// The core the deferred log is written on; other cores' are made by tests as they need them.
static constexpr unsigned OWNER = 7;

static void start(void) {
    kernel = (struct Log){.buffer = {.storage = kernelStorage, .size = sizeof(kernelStorage)},
                          .clock_ns = fakeClock,
                          .consoleLevel = LOG_CONSOLE_LEVEL_DEFAULT};
    seen = (struct Collected){};
    console = (struct LogConsole){.write = collectWrite, .context = &seen};
    logAddConsole(&kernel, &console);
    deferredLogInit(&deferred, deferredStorage, sizeof(deferredStorage), OWNER, &kernel);
    now_ns = 0;
    step_ns = 0;
}

// One line written as its writing context does: the batch marked from Begin to End.
[[gnu::format(printf, 3, 4)]] static void writeLine(struct DeferredLog *into, int level, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    logWriteListTo(deferredLogBegin(into), level, format, arguments);
    va_end(arguments);
    deferredLogEnd(into);
}

// Nothing reaches the kernel's log until the copy, and then each line keeps the time it was written at, not the
// copy's, with its level.
TEST(deferredLinesWaitAndKeepTheirTimes) {
    start();
    now_ns = 5000;
    writeLine(&deferred, LOG_EMERG, "Uhhuh. NMI received for unknown reason %02x on CPU %d.", 0x20, 0);
    now_ns = 7000;
    writeLine(&deferred, LOG_DEBUG, "hidden by the console level");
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
        writeLine(&deferred, LOG_EMERG, "written during the copy");
    }
}

TEST(aLineWrittenDuringACopyWaitsForTheNext) {
    start();
    console.write = interruptingWrite;
    writeLine(&deferred, LOG_EMERG, "first");
    writeLine(&deferred, LOG_EMERG, "second");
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
        writeLine(&deferred, LOG_EMERG, "%s", line);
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

// A panic copies the panicking core's own deferred logs before its report, every other core's after its call trace:
// each call takes only its own.
TEST(aPanicCopiesItsOwnCoresLogsApartFromTheOthers) {
    start();
    static char otherStorage[512];
    static struct DeferredLog other;
    static char sameStorage[512];
    static struct DeferredLog same;
    deferredLogInit(&other, otherStorage, sizeof(otherStorage), OWNER + 1, &kernel);
    deferredLogInit(&same, sameStorage, sizeof(sameStorage), OWNER, &kernel);
    writeLine(&deferred, LOG_EMERG, "from the NMI");
    writeLine(&same, LOG_EMERG, "from the machine check");
    writeLine(&other, LOG_EMERG, "from another core");
    deferredLogFlushCore(&kernel, OWNER);
    CHECK(strstr(seen.text, "] from the NMI\n") != nullptr);
    CHECK(strstr(seen.text, "] from the machine check\n") != nullptr);
    CHECK(strstr(seen.text, "another core") == nullptr);
    CHECK(deferredLogPending(&other));
    writeLine(&deferred, LOG_EMERG, "the panicking core's, later");
    deferredLogFlushOthers(&kernel, OWNER);
    CHECK(strstr(seen.text, "] from another core\n") != nullptr);
    CHECK(strstr(seen.text, "later") == nullptr);
    deferredLogFlushCore(&kernel, OWNER);
    CHECK(!deferredLogPending(&deferred));
    CHECK(!deferredLogPending(&same));
    CHECK(!deferredLogPending(&other));
}

// Another core copies a log only once its writer has ended the batch it was in: one still writing after
// DEFERRED_LOG_WAIT_NS keeps its lines, none read half-written, and the next copy brings them.
TEST(anotherCoreWaitsForTheWritersBatchThenGivesUp) {
    start();
    step_ns = 1'000'000;
    struct Log *ring = deferredLogBegin(&deferred);
    logWriteTo(ring, LOG_EMERG, "first of the batch");
    CHECK(!deferredLogFlushFrom(&deferred, &kernel));
    CHECK(now_ns >= DEFERRED_LOG_WAIT_NS);
    CHECK(now_ns < 2 * DEFERRED_LOG_WAIT_NS);
    CHECK_EQUAL(seen.length, (size_t)0);
    logWriteTo(ring, LOG_EMERG, "last of the batch");
    deferredLogEnd(&deferred);
    CHECK(deferredLogFlushFrom(&deferred, &kernel));
    const char *first = strstr(seen.text, "] first of the batch\n");
    REQUIRE(first != nullptr);
    CHECK(strstr(first, "] last of the batch\n") != nullptr);
    CHECK(!deferredLogPending(&deferred));
}

// A writer on its own core ending its batch while another core waits: the whole batch is copied, after the wait.
static struct Log *batchRing;
static bool batchEnded;

static void endBatchLater(void *) {
    TEST_WAIT_FOR(__atomic_load_n(&deferred.active, __ATOMIC_ACQUIRE) == 1);
    logWriteTo(batchRing, LOG_EMERG, "written while the other core waited");
    __atomic_store_n(&batchEnded, true, __ATOMIC_RELEASE);
    deferredLogEnd(&deferred);
}

TEST(anotherCoreCopiesTheBatchOnceItEnds) {
    start();
    batchEnded = false;
    batchRing = deferredLogBegin(&deferred);
    logWriteTo(batchRing, LOG_EMERG, "started before the copy");
    struct TestThread *writer = testThreadStart(endBatchLater, nullptr);
    REQUIRE(writer != nullptr);
    CHECK(deferredLogFlushFrom(&deferred, &kernel));
    CHECK(__atomic_load_n(&batchEnded, __ATOMIC_ACQUIRE));
    REQUIRE(testThreadJoin(writer));
    CHECK_EQUAL(seen.text,
                "[    0.000000] started before the copy\n[    0.000000] written while the other core waited\n");
}

// While one core copies a log, its own core's copy leaves it, rather than reading the ring the other is reading.
TEST(aCoresOwnCopyLeavesALogAnotherIsCopying) {
    start();
    writeLine(&deferred, LOG_EMERG, "taken by the other core");
    __atomic_store_n(&deferred.copying, true, __ATOMIC_RELEASE);
    deferredLogFlush(&deferred, &kernel);
    CHECK_EQUAL(seen.length, (size_t)0);
    CHECK(deferredLogPending(&deferred));
    __atomic_store_n(&deferred.copying, false, __ATOMIC_RELEASE);
    deferredLogFlush(&deferred, &kernel);
    CHECK_EQUAL(seen.text, "[    0.000000] taken by the other core\n");
}

// Another core held up past the wait by a copy on the log's own core gives up without reading.
TEST(anotherCoreGivesUpOnALogItsOwnCoreIsCopying) {
    start();
    step_ns = 1'000'000;
    writeLine(&deferred, LOG_EMERG, "kept");
    __atomic_store_n(&deferred.copying, true, __ATOMIC_RELEASE);
    CHECK(!deferredLogFlushFrom(&deferred, &kernel));
    CHECK_EQUAL(seen.length, (size_t)0);
    __atomic_store_n(&deferred.copying, false, __ATOMIC_RELEASE);
    CHECK(deferredLogFlushFrom(&deferred, &kernel));
    CHECK(strstr(seen.text, "] kept\n") != nullptr);
}
