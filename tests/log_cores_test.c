// The log with many cores writing (log/log.h), on real Windows threads standing in for them: the ring under its lock,
// and one core printing at a time, which prints the lines the others leave.
#include <stdio.h>
#include <string.h>

#include "arch/spinlock.h"
#include "log/log.h"
#include "log_helpers.h"
#include "test.h"
#include "thread_helpers.h"

static constexpr unsigned CORES = 8;
static struct SpinNodes nodes[CORES];
static thread_local unsigned threadCore;

static unsigned currentCore(void) {
    return threadCore;
}

// Big enough that no line is dropped while one core prints for all.
static char storage[256 * 1024];
static struct Log log;
static struct LogConsole console;

static void startLog(void (*write)(void *context, const char *text, size_t length), void *context) {
    spinLockUseCores(&(struct SpinCores){.nodes = nodes, .count = CORES, .thisCore = currentCore});
    memset(storage, 0, sizeof(storage));
    log = (struct Log){.buffer = {.storage = storage, .size = sizeof(storage)},
                       .consoleLevel = LOG_CONSOLE_LEVEL_DEFAULT};
    console = (struct LogConsole){.write = write, .context = context};
    logAddConsole(&log, &console);
}

// A console that holds the first core printing in its first write until let go, as a slow serial port would.
static struct Collected held;
static bool holding;
static bool letGo;

static void holdingWrite(void *context, const char *text, size_t length) {
    if (__atomic_load_n(&holding, __ATOMIC_ACQUIRE)) {
        __atomic_store_n(&holding, false, __ATOMIC_RELEASE);
        while (!__atomic_load_n(&letGo, __ATOMIC_ACQUIRE)) {
            testThreadYield();
        }
    }
    collectWrite(context, text, length);
}

static bool firstWritten;

static void writeFirst(void *argument) {
    (void)argument;
    threadCore = 1;
    logWriteTo(&log, LOG_INFO, "first");
    __atomic_store_n(&firstWritten, true, __ATOMIC_RELEASE);
}

// A core logging while another prints does not wait for it: its line is kept and the printing core prints it, after
// its own, before it lets go (Linux's console_unlock).
TEST(aLineLoggedWhileAnotherCorePrintsIsPrintedByThatCore) {
    startLog(holdingWrite, &held);
    held = (struct Collected){};
    firstWritten = false;
    letGo = false;
    __atomic_store_n(&holding, true, __ATOMIC_RELEASE);
    struct TestThread *thread = testThreadStart(writeFirst, nullptr);
    REQUIRE(thread != nullptr);
    TEST_WAIT_FOR(!__atomic_load_n(&holding, __ATOMIC_ACQUIRE));

    logWriteTo(&log, LOG_INFO, "second");
    CHECK(!__atomic_load_n(&firstWritten, __ATOMIC_ACQUIRE));
    CHECK_EQUAL(held.text, "");

    __atomic_store_n(&letGo, true, __ATOMIC_RELEASE);
    REQUIRE(testThreadJoin(thread));
    CHECK_EQUAL(held.text, "[    0.000000] first\n[    0.000000] second\n");
}

// logSync returns only once every line is printed, even one left to another core still printing: before the kernel
// ends QEMU, or that core's last lines are lost with it.
static bool syncReturned;
// Whether "second" was printed by the time the sync returned.
static bool synced;

static void syncLog(void *argument) {
    (void)argument;
    threadCore = 2;
    logSync(&log);
    __atomic_store_n(&synced, strstr(held.text, "] second\n") != nullptr, __ATOMIC_RELEASE);
    __atomic_store_n(&syncReturned, true, __ATOMIC_RELEASE);
}

TEST(aSyncWaitsForTheLinesAnotherCoreIsPrinting) {
    startLog(holdingWrite, &held);
    held = (struct Collected){};
    syncReturned = false;
    synced = false;
    letGo = false;
    __atomic_store_n(&holding, true, __ATOMIC_RELEASE);
    struct TestThread *printer = testThreadStart(writeFirst, nullptr);
    REQUIRE(printer != nullptr);
    TEST_WAIT_FOR(!__atomic_load_n(&holding, __ATOMIC_ACQUIRE));
    logWriteTo(&log, LOG_INFO, "second");
    struct TestThread *syncer = testThreadStart(syncLog, nullptr);
    REQUIRE(syncer != nullptr);
    for (unsigned turn = 0; turn < 1000; turn++) {
        testThreadYield();
    }
    CHECK(!__atomic_load_n(&syncReturned, __ATOMIC_ACQUIRE));
    __atomic_store_n(&letGo, true, __ATOMIC_RELEASE);
    REQUIRE(testThreadJoin(printer));
    REQUIRE(testThreadJoin(syncer));
    CHECK(__atomic_load_n(&synced, __ATOMIC_ACQUIRE));
}

// Every core logs many lines at once: each prints whole, once, and each core's in the order it wrote them.
// All of them fit the ring (about 36 bytes a record), so none is dropped however far the printing core falls behind.
static constexpr unsigned LINES_A_CORE = 800;
static uint32_t nextLine[CORES];
static unsigned linesSeen;
static unsigned linesWrong;

// Called by one core at a time, the printing one: no lock needed here.
static void checkingWrite(void *context, const char *text, size_t length) {
    (void)context;
    unsigned core = 0;
    unsigned line = 0;
    char copy[64] = {};
    if (length >= sizeof(copy) || length < 5 || memcmp(text, "core ", 5) != 0) {
        return;
    }
    memcpy(copy, text, length);
    if (sscanf(copy, "core %u line %u", &core, &line) != 2 || core >= CORES || line != nextLine[core]) {
        linesWrong++;
        return;
    }
    nextLine[core]++;
    linesSeen++;
}

static void writeMany(void *argument) {
    threadCore = (unsigned)(uintptr_t)argument;
    for (unsigned line = 0; line < LINES_A_CORE; line++) {
        logWriteTo(&log, LOG_INFO, "core %u line %u", threadCore, line);
    }
}

TEST(linesFromEveryCoreAtOncePrintWholeAndInOrder) {
    startLog(checkingWrite, nullptr);
    memset(nextLine, 0, sizeof(nextLine));
    linesSeen = 0;
    linesWrong = 0;
    struct TestThread *threads[CORES];
    for (unsigned core = 0; core < CORES; core++) {
        REQUIRE((threads[core] = testThreadStart(writeMany, (void *)(uintptr_t)core)) != nullptr);
    }
    for (unsigned core = 0; core < CORES; core++) {
        REQUIRE(testThreadJoin(threads[core]));
    }
    CHECK_EQUAL(linesWrong, 0u);
    CHECK_EQUAL(linesSeen, CORES * LINES_A_CORE);
    CHECK_EQUAL(log.buffer.nextSequence, (uint64_t)CORES * LINES_A_CORE);
}
