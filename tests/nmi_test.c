// The NMI's C side (irq/nmi.h): Linux's exc_nmi latch and default_do_nmi, its messages and settings
// (arch/x86/kernel/nmi.c, asm/mach_traps.h).
#include <string.h>

#include "fake_system_port.h"
#include "irq/nmi.h"
#include "log/log.h"
#include "log_helpers.h"
#include "settings/settings.h"
#include "test.h"

static char logStorage[8192];
static struct Log log;
static struct Collected seen;
static struct LogConsole console;
static char deferredStorage[4096];
static struct NmiHandlers handlers;
static struct NmiCore core;
static struct InterruptFrame frame;

// A clock standing still unless a test moves it; the moving one goes on 1 µs each read, so a wait ends.
static uint64_t now_ns;
static uint64_t stillClock(void) {
    return now_ns;
}
static uint64_t movingClock(void) {
    now_ns += 1000;
    return now_ns;
}

static unsigned registersShown;
static void showRegisters(struct Log *target, const struct InterruptFrame *) {
    registersShown++;
    logWriteTo(target, LOG_WARNING, "RIP: registers");
}

static void ignore(void *, const char *, va_list) {}
static const struct SettingsReport QUIET = {.error = ignore, .notice = ignore};

static void apply(const char *line) {
    struct SettingsUnknown unknown;
    settingsApply(line, &nmiSettings, 1, &QUIET, &unknown);
}

static void start(void) {
    log = (struct Log){.buffer = {.storage = logStorage, .size = sizeof(logStorage)},
                       .clock_ns = stillClock,
                       .consoleLevel = LOG_CONSOLE_LEVEL_DEBUG};
    seen = (struct Collected){};
    console = (struct LogConsole){.write = collectWrite, .context = &seen};
    logAddConsole(&log, &console);
    handlers = (struct NmiHandlers){};
    core = (struct NmiCore){.cpu = 0,
                            .handlers = &handlers,
                            .uhhuh = RATE_LIMIT_DEFAULT,
                            .dazed = RATE_LIMIT_DEFAULT,
                            .tooLong = RATE_LIMIT_DEFAULT,
                            .showRegisters = showRegisters};
    deferredLogInit(&core.log, deferredStorage, sizeof(deferredStorage), 0, &log);
    frame = (struct InterruptFrame){.rip = 0xffffffff80001000, .vector = 2};
    fakeSystemPortReset();
    apply("sysctl.kernel.unknown_nmi_panic=0 sysctl.kernel.panic_on_unrecovered_nmi=0 sysctl.kernel.panic_on_io_nmi=0");
    registersShown = 0;
    now_ns = 0;
}

// What the NMI wrote, copied into the test's log.
static const char *written(void) {
    deferredLogFlush(&core.log, &log);
    return seen.text;
}

// The line numbered index of what the log printed, without its newline; empty past the last.
static const char *line(unsigned index) {
    static char text[256];
    const char *at = seen.text;
    for (unsigned skipped = 0; skipped < index && at != nullptr; skipped++) {
        at = strchr(at, '\n');
        at = at != nullptr ? at + 1 : nullptr;
    }
    size_t length = at != nullptr ? strcspn(at, "\n") : 0;
    length = length < sizeof(text) - 1 ? length : sizeof(text) - 1;
    memcpy(text, at != nullptr ? at : "", length);
    text[length] = '\0';
    return text;
}

static unsigned linesHolding(const char *text) {
    unsigned count = 0;
    for (const char *at = seen.text; (at = strstr(at, text)) != nullptr; at++) {
        count++;
    }
    return count;
}

static unsigned calls[2];
static int claimOne(enum NmiType, struct InterruptFrame *) {
    calls[0]++;
    return NMI_HANDLED;
}
static int claimNone(enum NmiType, struct InterruptFrame *) {
    calls[1]++;
    return NMI_DONE;
}

// Linux's latch: an NMI finding one running is latched and returns; the running one goes round once more, however
// many came meanwhile, as the CPU keeps one.
TEST(anNmiDuringAnotherIsLatchedAndRunsOnceMore) {
    start();
    CHECK(nmiEnter(&core));
    CHECK(!nmiEnter(&core));
    CHECK(!nmiEnter(&core));
    CHECK_EQUAL(core.state, NMI_LATCHED);
    CHECK(nmiLeave(&core));
    CHECK(!nmiLeave(&core));
    CHECK_EQUAL(core.state, NMI_NOT_RUNNING);
    CHECK(nmiEnter(&core));
    CHECK(!nmiLeave(&core));
}

// Linux's default_do_nmi: every local handler runs, as two sources may share one latched NMI; one claiming it is
// enough, and port 0x61 is then not read for a reason.
TEST(everyLocalHandlerRunsAndAClaimEndsIt) {
    start();
    struct NmiAction one = {.handler = claimNone, .name = "none"};
    struct NmiAction two = {.handler = claimOne, .name = "one"};
    nmiRegister(&handlers, NMI_LOCAL, &one, false);
    nmiRegister(&handlers, NMI_LOCAL, &two, false);
    calls[0] = calls[1] = 0;
    fakeSystemPort.value = 0x80;
    CHECK(nmiHandle(&core, &frame) == nullptr);
    CHECK_EQUAL(calls[0], 1u);
    CHECK_EQUAL(calls[1], 1u);
    CHECK_EQUAL(written(), "");
}

static unsigned order[3];
static unsigned orderCount;
static int recordFirst(enum NmiType, struct InterruptFrame *) {
    order[orderCount++] = 1;
    return NMI_DONE;
}
static int recordSecond(enum NmiType, struct InterruptFrame *) {
    order[orderCount++] = 2;
    return NMI_DONE;
}

// Added handlers run after the ones before them; NMI_FLAG_FIRST's before every one.
TEST(handlersRunInTheirOrderAndFirstGoesFirst) {
    start();
    struct NmiAction second = {.handler = recordSecond, .name = "second"};
    struct NmiAction first = {.handler = recordFirst, .name = "first"};
    nmiRegister(&handlers, NMI_LOCAL, &second, false);
    nmiRegister(&handlers, NMI_LOCAL, &first, true);
    orderCount = 0;
    nmiHandle(&core, &frame);
    REQUIRE_EQUAL(orderCount, 2u);
    CHECK_EQUAL(order[0], 1u);
    CHECK_EQUAL(order[1], 2u);
}

// Nothing claims it and port 0x61 names no reason: Linux's two lines, and the kernel goes on.
TEST(anUnknownNmiIsLoggedAndSurvived) {
    start();
    fakeSystemPort.value = 0x20;
    CHECK(nmiHandle(&core, &frame) == nullptr);
    written();
    CHECK_EQUAL(line(0), "[    0.000000] Uhhuh. NMI received for unknown reason 20 on CPU 0.");
    CHECK_EQUAL(line(1), "[    0.000000] Dazed and confused, but trying to continue");
    CHECK_EQUAL(line(2), "");
    CHECK_EQUAL(core.unknown, 1u);
}

// unknown_nmi_panic, or panic_on_unrecovered_nmi: the first line, then Linux's panic.
TEST(anUnknownNmiPanicsWhenTheSettingsSay) {
    start();
    apply("unknown_nmi_panic");
    CHECK_EQUAL(nmiHandle(&core, &frame), "NMI: Not continuing");
    written();
    CHECK_EQUAL(line(0), "[    0.000000] Uhhuh. NMI received for unknown reason 00 on CPU 0.");
    CHECK_EQUAL(line(1), "");
    start();
    apply("sysctl.kernel.panic_on_unrecovered_nmi=1");
    CHECK_EQUAL(nmiHandle(&core, &frame), "NMI: Not continuing");
}

// An unknown handler claiming it silences the lines.
TEST(anUnknownHandlerMayClaimIt) {
    start();
    struct NmiAction action = {.handler = claimOne, .name = "unknown"};
    nmiRegister(&handlers, NMI_UNKNOWN, &action, false);
    CHECK(nmiHandle(&core, &frame) == nullptr);
    CHECK_EQUAL(written(), "");
}

// Two handlers claimed the last NMI: the next one at the same RIP, unclaimed, is the second source's, already handled,
// and is swallowed; one elsewhere is unknown.
static unsigned claims;
static int claimTwiceThenNone(enum NmiType, struct InterruptFrame *) {
    if (claims == 0) {
        return NMI_DONE;
    }
    claims--;
    return 2;
}

TEST(aBackToBackNmiAfterTwoClaimsIsSwallowed) {
    start();
    struct NmiAction action = {.handler = claimTwiceThenNone, .name = "two"};
    nmiRegister(&handlers, NMI_LOCAL, &action, false);
    claims = 1;
    nmiHandle(&core, &frame);
    nmiHandle(&core, &frame);
    CHECK_EQUAL(core.swallowed, 1u);
    CHECK_EQUAL(written(), "");
    frame.rip += 4;
    nmiHandle(&core, &frame);
    CHECK_EQUAL(core.unknown, 1u);
}

// Bit 7, SERR: Linux's line, then the line cleared and turned off by writing bit 2 with the low four bits kept.
TEST(aPciSystemErrorIsLoggedAndItsLineTurnedOff) {
    start();
    fakeSystemPort.value = 0x83;
    CHECK(nmiHandle(&core, &frame) == nullptr);
    written();
    CHECK_EQUAL(line(0), "[    0.000000] NMI: PCI system error (SERR) for reason 83 on CPU 0.");
    CHECK_EQUAL(line(1), "[    0.000000] Dazed and confused, but trying to continue");
    CHECK_EQUAL(line(2), "");
    REQUIRE_EQUAL(fakeSystemPort.writeCount, (size_t)1);
    CHECK_EQUAL(fakeSystemPort.writes[0], (uint8_t)0x07);
    start();
    apply("sysctl.kernel.panic_on_unrecovered_nmi=1");
    fakeSystemPort.value = 0x80;
    CHECK_EQUAL(nmiHandle(&core, &frame), "NMI: Not continuing");
}

// Bit 6, IOCHK: Linux's line and the registers, then the line cleared by bit 3 and set again 2 s later.
TEST(anIoCheckIsLoggedAndItsLineClearedForTwoSeconds) {
    start();
    log.clock_ns = movingClock;
    fakeSystemPort.value = 0x41;
    CHECK(nmiHandle(&core, &frame) == nullptr);
    CHECK(strstr(written(), "] NMI: IOCK error (debug interrupt?) for reason 41 on CPU 0.\n") != nullptr);
    CHECK_EQUAL(registersShown, 1u);
    REQUIRE_EQUAL(fakeSystemPort.writeCount, (size_t)2);
    CHECK_EQUAL(fakeSystemPort.writes[0], (uint8_t)0x09);
    CHECK_EQUAL(fakeSystemPort.writes[1], (uint8_t)0x01);
    CHECK(now_ns >= 2'000'000'000);
    start();
    apply("sysctl.kernel.panic_on_io_nmi=1");
    fakeSystemPort.value = 0x40;
    CHECK_EQUAL(nmiHandle(&core, &frame), "NMI IOCK error: Not continuing");
    CHECK_EQUAL(fakeSystemPort.writeCount, (size_t)0);
}

// SERR comes before IOCHK; a handler of the reason's type claiming it silences the lines and leaves the port.
TEST(aReasonsHandlerMayClaimIt) {
    start();
    struct NmiAction action = {.handler = claimOne, .name = "serr"};
    nmiRegister(&handlers, NMI_SERR, &action, false);
    fakeSystemPort.value = 0xc0;
    CHECK(nmiHandle(&core, &frame) == nullptr);
    CHECK_EQUAL(written(), "");
    CHECK_EQUAL(fakeSystemPort.writeCount, (size_t)0);
}

// A handler running 1 ms or more is logged when it is its longest yet: Linux's nmi_check_duration.
static unsigned slowRuns;
static int slow(enum NmiType, struct InterruptFrame *) {
    now_ns += slowRuns++ == 0 ? 2'500'000 : 1'500'000;
    return NMI_HANDLED;
}

TEST(aSlowHandlerIsLoggedWhenItsSlowestYet) {
    start();
    struct NmiAction action = {.handler = slow, .name = "slowHandler"};
    nmiRegister(&handlers, NMI_LOCAL, &action, false);
    slowRuns = 0;
    nmiHandle(&core, &frame);
    nmiHandle(&core, &frame);
    written();
    CHECK_EQUAL(line(0), "[    0.002500] INFO: NMI handler (slowHandler) took too long to run: 2.500 msecs");
    CHECK_EQUAL(line(1), "");
}

// Linux's pr_emerg_ratelimited: ten lines in 5 s, then quiet; the next one after says how many were held back.
TEST(anNmiStormIsRateLimited) {
    start();
    for (unsigned count = 0; count < 15; count++) {
        nmiHandle(&core, &frame);
        frame.rip++;
    }
    written();
    CHECK_EQUAL(linesHolding("Uhhuh."), 10u);
    CHECK_EQUAL(linesHolding("Dazed"), 10u);
    now_ns += 6'000'000'000;
    nmiHandle(&core, &frame);
    written();
    CHECK_EQUAL(linesHolding("Uhhuh."), 11u);
    CHECK(strstr(seen.text, "] nmiUnknown: 5 callbacks suppressed\n") != nullptr);
}
