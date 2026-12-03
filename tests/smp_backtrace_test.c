#include <string.h>

#include "lib/bitmap.h"
#include "log/deferred.h"
#include "log_helpers.h"
#include "smp/backtrace.h"
#include "test.h"

// NMI backtraces of every core, as Linux's nmi_trigger_cpumask_backtrace and nmi_cpu_backtrace (smp/backtrace.h).
// The cores here answer the fake NMI at once, on the caller's thread, each into its own deferred log; the clock moves
// 1 ms each time it is read.

// Four cores, numbered far from the other tests' cores, whose deferred logs share the list a copy walks.
static constexpr unsigned CORES = 4;
static constexpr unsigned FIRST_CORE = 40;
static constexpr unsigned POSSIBLE = FIRST_CORE + CORES;
static uint32_t apicIds[POSSIBLE];

static uint64_t online[1];
static uint64_t pending[1];
static uint64_t asked[1];
static struct SmpBacktrace backtrace;
static uint64_t clock_ns;

static char kernelStorage[16384];
static struct Log kernel;
static struct Collected seen;
static struct LogConsole console;
static char coreStorage[CORES][2048];
static struct DeferredLog coreLogs[CORES];

// What each core does when sent an NMI, where it is, and how many it was sent.
static bool answers[CORES];
// Copies its own lines once its NMI returns, as a core that is not stuck does by irq work.
static bool copiesOwn[CORES];
static uintptr_t ripOf[CORES];
static unsigned nmisSent[CORES];
static unsigned ownShown;

static constexpr uintptr_t IDLE_RIP = 0xffffffff80000106;
static constexpr uintptr_t BUSY_RIP = 0xffffffff80002000;

static unsigned coreOf(uint32_t apicId) {
    return apicId / 2;
}

static void sendNmi(uint32_t apicId) {
    unsigned core = coreOf(apicId);
    nmisSent[core]++;
    if (answers[core]) {
        struct InterruptFrame frame = {.rip = ripOf[core], .vector = 2};
        CHECK(smpBacktraceTake(&backtrace, FIRST_CORE + core, &frame, &coreLogs[core]));
        if (copiesOwn[core]) {
            deferredLogFlush(&coreLogs[core], &kernel);
        }
    }
}

static uint64_t now(void) {
    clock_ns += 1'000'000;
    return clock_ns;
}

static bool inIdle(uintptr_t rip) {
    return rip >= 0xffffffff80000100 && rip < 0xffffffff80000110;
}

static void show(struct Log *log, const struct InterruptFrame *frame) {
    if (frame == nullptr) {
        ownShown++;
        logWriteTo(log, LOG_WARNING, "Call trace: own");
        return;
    }
    logWriteTo(log, LOG_WARNING, "RIP: 0010:%#llx", (unsigned long long)frame->rip);
}

static struct Symbol symbolRoom[2];
static char symbolNames[32];
static struct SymbolTable symbols;

static const struct SymbolTable *symbolsNow(void) {
    return &symbols;
}

static const struct SmpBacktraceOps OPS = {
    .sendNmi = sendNmi, .now = now, .inIdle = inIdle, .show = show, .symbols = symbolsNow};

static uint64_t kernelClock(void) {
    return clock_ns;
}

// Every core online and busy; each answers its NMI unless told otherwise.
static void setUp(void) {
    online[0] = 0xfull << FIRST_CORE;
    pending[0] = 0;
    asked[0] = 0;
    backtrace = (struct SmpBacktrace){
        .ops = &OPS, .online = online, .pending = pending, .asked = asked, .apicIds = apicIds, .possible = POSSIBLE};
    clock_ns = 0;
    ownShown = 0;
    kernel = (struct Log){.buffer = {.storage = kernelStorage, .size = sizeof(kernelStorage)},
                          .clock_ns = kernelClock,
                          .consoleLevel = LOG_CONSOLE_LEVEL_DEBUG};
    seen = (struct Collected){};
    console = (struct LogConsole){.write = collectWrite, .context = &seen};
    logAddConsole(&kernel, &console);
    for (unsigned core = 0; core < CORES; core++) {
        answers[core] = true;
        copiesOwn[core] = false;
        ripOf[core] = BUSY_RIP;
        nmisSent[core] = 0;
        apicIds[FIRST_CORE + core] = 2 * core;
        deferredLogInit(&coreLogs[core], coreStorage[core], sizeof(coreStorage[core]), FIRST_CORE + core, &kernel);
    }
    symbolsInit(&symbols, symbolRoom, 2, symbolNames, sizeof(symbolNames));
    symbolsAdd(&symbols, 0xffffffff80000100, 0x10, SYMBOL_FUNCTION, "cpuWaitForInterrupt", 19);
    symbolsFinish(&symbols);
}

// Each of lines in text, in order.
static bool inOrder(const char *text, const char *const *lines, size_t count) {
    const char *at = text;
    for (size_t line = 0; line < count; line++) {
        at = strstr(at, lines[line]);
        if (at == nullptr) {
            return false;
        }
    }
    return true;
}

// Linux's order: the caller's own trace taken directly, then the NMIs to the rest; each core's backtrace in its own
// deferred log until copied, between Linux's line naming them and the end.
TEST(everyCoreIsBacktracedInLinuxsOrder) {
    setUp();
    copiesOwn[0] = true;
    CHECK(smpBacktraceSend(&backtrace, FIRST_CORE + 1, -1, &kernel));
    CHECK_EQUAL(ownShown, 1u);
    CHECK_EQUAL(nmisSent[0], 1u);
    CHECK_EQUAL(nmisSent[1], 0u);
    CHECK_EQUAL(nmisSent[2], 1u);
    CHECK(strstr(seen.text, "cpu 42") == nullptr);
    smpBacktraceReport(&backtrace, &kernel);
    const char *lines[] = {
        "] NMI backtrace for cpu 41\n",
        "] Call trace: own\n",
        "] Sending NMI from CPU 41 to CPUs 40,42-43:\n",
    };
    CHECK(inOrder(seen.text, lines, 3));
    CHECK(strstr(seen.text, "] NMI backtrace for cpu 40\n[    0.000000] RIP: 0010:0xffffffff80002000\n") != nullptr);
    CHECK(strstr(seen.text, "] Sending NMI") < strstr(seen.text, "] NMI backtrace for cpu 43\n"));
    CHECK(strstr(seen.text, "After 10 seconds") == nullptr);
    CHECK(bitmapEmpty(pending, POSSIBLE));
}

// Offline cores are not sent the NMI; an excluded core neither (Linux's trigger_allbutcpu_cpu_backtrace, a panic's).
TEST(onlyOnlineCoresButTheExcludedAreSentTheNmi) {
    setUp();
    bitmapClear(online, FIRST_CORE + 3);
    CHECK(smpBacktraceSend(&backtrace, FIRST_CORE, FIRST_CORE, nullptr));
    CHECK_EQUAL(ownShown, 0u);
    CHECK_EQUAL(nmisSent[0], 0u);
    CHECK_EQUAL(nmisSent[1], 1u);
    CHECK_EQUAL(nmisSent[2], 1u);
    CHECK_EQUAL(nmisSent[3], 0u);
    // Without a log the line naming them waits for the report.
    CHECK_EQUAL(seen.length, (size_t)0);
    smpBacktraceReport(&backtrace, &kernel);
    CHECK(strstr(seen.text, "] Sending NMI from CPU 40 to CPUs 41-42:\n") != nullptr);
    CHECK(strstr(seen.text, "] Sending NMI from CPU 40 to CPUs 41-42:\n") < strstr(seen.text, "cpu 41\n"));
}

// A core that never answers is waited for 10 s, then named, as Linux's; the rest are copied all the same.
TEST(aCoreThatNeverAnswersIsNamedAfterTenSeconds) {
    setUp();
    answers[2] = false;
    CHECK(smpBacktraceSend(&backtrace, FIRST_CORE, FIRST_CORE, nullptr));
    CHECK(clock_ns >= SMP_BACKTRACE_WAIT_NS);
    CHECK(clock_ns < SMP_BACKTRACE_WAIT_NS + 10'000'000);
    smpBacktraceReport(&backtrace, &kernel);
    const char *lines[] = {
        "] Sending NMI from CPU 40 to CPUs 41-43:\n",
        "] NMI backtrace for cpu 41\n",
        "] After 10 seconds, these CPUS still haven't responded to the NMI: 42\n",
    };
    CHECK(inOrder(seen.text, lines, 3));
    CHECK(strstr(seen.text, "] NMI backtrace for cpu 43\n") < strstr(seen.text, "] After 10 seconds"));
}

// Linux's backtrace_flag: a second request while one runs is dropped, so no core's trace is written twice; the next
// one, after, runs.
TEST(oneBacktraceAtATime) {
    setUp();
    CHECK(smpBacktraceSend(&backtrace, FIRST_CORE, FIRST_CORE, nullptr));
    CHECK(!smpBacktraceSend(&backtrace, FIRST_CORE + 1, -1, &kernel));
    CHECK_EQUAL(nmisSent[0] + nmisSent[2] + nmisSent[3], 2u);
    smpBacktraceReport(&backtrace, &kernel);
    CHECK(smpBacktraceSend(&backtrace, FIRST_CORE + 1, -1, &kernel));
    smpBacktraceReport(&backtrace, &kernel);
}

// An idle core is skipped, saying where it idles, as Linux's unless nmi_backtrace.backtrace_idle; its bit cleared
// all the same.
TEST(anIdleCoreIsSkippedUnlessAskedFor) {
    setUp();
    ripOf[2] = IDLE_RIP;
    CHECK(smpBacktraceSend(&backtrace, FIRST_CORE, FIRST_CORE, nullptr));
    smpBacktraceReport(&backtrace, &kernel);
    CHECK(strstr(seen.text, "] NMI backtrace for cpu 42 skipped: idling at cpuWaitForInterrupt+0x6/0x10\n") != nullptr);
    CHECK(strstr(seen.text, "0xffffffff80000106") == nullptr);
    CHECK(strstr(seen.text, "After 10 seconds") == nullptr);
    setUp();
    ripOf[2] = IDLE_RIP;
    backtrace.idle = true;
    CHECK(smpBacktraceSend(&backtrace, FIRST_CORE, FIRST_CORE, nullptr));
    smpBacktraceReport(&backtrace, &kernel);
    CHECK(strstr(seen.text, "] NMI backtrace for cpu 42\n[    0.000000] RIP: 0010:0xffffffff80000106\n") != nullptr);
    CHECK(strstr(seen.text, "skipped") == nullptr);
}

// A core with no symbol for its idle place prints the address as Linux's %pS does with none.
TEST(anIdleCoreWithoutASymbolShowsItsAddress) {
    setUp();
    symbols.count = 0;
    ripOf[2] = IDLE_RIP;
    CHECK(smpBacktraceSend(&backtrace, FIRST_CORE, FIRST_CORE, nullptr));
    smpBacktraceReport(&backtrace, &kernel);
    CHECK(strstr(seen.text, "] NMI backtrace for cpu 42 skipped: idling at 0xffffffff80000106\n") != nullptr);
}

// An NMI on a core not asked is not the backtrace's: Linux's NMI_DONE, nothing written.
TEST(anNmiNotAskedForIsLeft) {
    setUp();
    struct InterruptFrame frame = {.rip = BUSY_RIP, .vector = 2};
    CHECK(!smpBacktraceTake(&backtrace, FIRST_CORE + 1, &frame, &coreLogs[1]));
    CHECK(!deferredLogPending(&coreLogs[1]));
    CHECK(!smpBacktraceTake(&backtrace, FIRST_CORE + CORES, &frame, &coreLogs[1]));
}

// A core that copies its own lines as soon as its NMI returns still comes after the line naming the cores: with a
// log, the requester writes it before it sends any NMI.
TEST(aCoreCopyingItsOwnLinesComesAfterTheLineNamingIt) {
    setUp();
    copiesOwn[2] = true;
    CHECK(smpBacktraceSend(&backtrace, FIRST_CORE, FIRST_CORE, &kernel));
    const char *named = strstr(seen.text, "] Sending NMI from CPU 40 to CPUs 41-43:\n");
    REQUIRE(named != nullptr);
    CHECK(named < strstr(seen.text, "] NMI backtrace for cpu 42\n"));
    smpBacktraceReport(&backtrace, &kernel);
}

// Linux's cpumask_copy: each request asks the cores online then, so a core that never answered the last one and has
// since gone offline is neither sent an NMI nor named again.
TEST(eachRequestAsksOnlyTheCoresOnlineThen) {
    setUp();
    answers[3] = false;
    CHECK(smpBacktraceSend(&backtrace, FIRST_CORE, FIRST_CORE, nullptr));
    smpBacktraceReport(&backtrace, &kernel);
    bitmapClear(online, FIRST_CORE + 3);
    seen = (struct Collected){};
    CHECK(smpBacktraceSend(&backtrace, FIRST_CORE, FIRST_CORE, nullptr));
    smpBacktraceReport(&backtrace, &kernel);
    CHECK_EQUAL(nmisSent[3], 1u);
    CHECK(strstr(seen.text, "] Sending NMI from CPU 40 to CPUs 41-42:\n") != nullptr);
    CHECK(strstr(seen.text, "After 10 seconds") == nullptr);
}
