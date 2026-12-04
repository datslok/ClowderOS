#include <string.h>

#include "lib/symbols.h"
#include "log/panic.h"
#include "log_helpers.h"
#include "settings/settings.h"
#include "test.h"

// What a panic prints, in Linux's order (kernel/panic.c): the message as Linux words it, the call stack, the end
// marker; the cat between the message and the stack.

static char storage[16384];
static struct Log log;
static struct Collected screen;
static struct LogConsole console;

static const uintptr_t FRAMES[] = {0xffffffff80001234, 0xffffffff80000100};

static const char *reportWith(const struct PanicReport *panic) {
    log = (struct Log){.buffer = {.storage = storage, .size = sizeof(storage)},
                       .consoleLevel = LOG_CONSOLE_LEVEL_DEFAULT};
    screen = (struct Collected){0};
    console = (struct LogConsole){.write = collectWrite, .context = &screen};
    logAddConsole(&log, &console);
    panicReport(&log, panic);
    return screen.text;
}

static const char *report(const uintptr_t *frames, size_t count, const struct SymbolTable *names) {
    return reportWith(
        &(struct PanicReport){.message = "boom", .returnAddresses = frames, .frameCount = count, .symbols = names});
}

// Linux's smp.c line, after the call stack (Linux's dump_stack comes before its smp_send_stop), only when a core
// needed an NMI.
TEST(coresStoppedByNmiAreSaidAfterTheCallStack) {
    const char *text = reportWith(&(struct PanicReport){
        .message = "boom", .returnAddresses = FRAMES, .frameCount = 2, .coresStoppedByNmi = true});
    const char *line = strstr(text, "] Shutting down cpus with NMI\n");
    REQUIRE(line != nullptr);
    CHECK(strstr(text, " #1 ") < line);
    CHECK(line < strstr(text, "---[ end"));
    CHECK(strstr(report(FRAMES, 2, nullptr), "Shutting down") == nullptr);
}

// Linux's panic_cpu: the first core to panic goes on, a second panic on it is a panic in the panic, and any other
// core stops.
TEST(theFirstCoreToPanicOwnsThePanic) {
    int owner = -1;
    CHECK_EQUAL(panicClaim(&owner, 2), PANIC_FIRST);
    CHECK_EQUAL(owner, 2);
    CHECK_EQUAL(panicClaim(&owner, 2), PANIC_AGAIN);
    CHECK_EQUAL(panicClaim(&owner, 0), PANIC_ELSEWHERE);
    CHECK_EQUAL(owner, 2);
}

// Linux's dump_kernel_offset, a panic notifier, so after the stack and the stop: the slide turns the raw addresses
// back into build/whisker.elf's.
TEST(thePanicSaysTheKernelsOffset) {
    const char *text = reportWith(&(struct PanicReport){.message = "boom",
                                                        .returnAddresses = FRAMES,
                                                        .frameCount = 2,
                                                        .coresStoppedByNmi = true,
                                                        .kernelOffset = 0x2a5f3000});
    // clang-format off
    const char *want = "] Kernel Offset: 0x2a5f3000 from 0xffffffff80000000 "
                       "(relocation range: 0xffffffff80000000-0xffffffffffffffff)\n";
    // clang-format on
    const char *line = strstr(text, want);
    REQUIRE(line != nullptr);
    CHECK(strstr(text, "Shutting down") < line);
    CHECK(line < strstr(text, "---[ end"));
}

TEST(aPanicSaysLinuxsWordsFirstAndLast) {
    const char *text = report(FRAMES, 2, nullptr);
    CHECK(strncmp(text, "[    0.000000] Kernel panic - not syncing: boom\n", 48) == 0);
    const char *end = "[    0.000000] ---[ end Kernel panic - not syncing: boom ]---\n";
    CHECK_EQUAL(text + strlen(text) - strlen(end), end);
}

// Raw addresses, nearest first, numbered: build/whisker.elf turns them into names (docs/architecture/log.md).
TEST(theCallStackListsEachReturnAddress) {
    const char *text = report(FRAMES, 2, nullptr);
    const char *lines[] = {"] Call trace:\n", "]  #0 ffffffff80001234\n", "]  #1 ffffffff80000100\n", "] ---[ end"};
    const char *at = text;
    for (size_t line = 0; line < sizeof(lines) / sizeof(lines[0]); line++) {
        at = strstr(at, lines[line]);
        REQUIRE(at != nullptr);
    }
}

TEST(aStackWithNoFramesSaysSo) {
    const char *text = report(FRAMES, 0, nullptr);
    CHECK(strstr(text, "] Call trace: none found\n[    0.000000] Kernel Offset: ") != nullptr);
    CHECK(strstr(text, " #0 ") == nullptr);
}

// The cat pushing the kernel off the table, between the message and the stack.
TEST(theCatComesBetweenTheMessageAndTheStack) {
    const char *text = report(FRAMES, 2, nullptr);
    const char *cat = strstr(text, "( o.o )");
    const char *kernel = strstr(text, "[ kernel ]");
    const char *crash = strstr(text, "*crash*");
    REQUIRE(cat != nullptr);
    REQUIRE(kernel != nullptr);
    REQUIRE(crash != nullptr);
    CHECK(strstr(text, "not syncing: boom") < cat);
    CHECK(crash < strstr(text, "Call trace"));
}

// Every line of it is an emergency, kept in the ring too: the screen console replays it.
TEST(thePanicIsKeptAsEmergencies) {
    report(FRAMES, 2, nullptr);
    struct LogCursor cursor = logBufferOldest(&log.buffer);
    struct LogRecord record;
    uint64_t dropped = 0;
    size_t records = 0;
    while (logBufferRead(&log.buffer, &cursor, &record, &dropped)) {
        CHECK_EQUAL(record.level, LOG_EMERG);
        records++;
    }
    CHECK(records > 5);
}

// As Linux's console_verbose: a panic prints whatever the console level, and so does every line after it.
TEST(aPanicPrintsAtAnyConsoleLevel) {
    log = (struct Log){.buffer = {.storage = storage, .size = sizeof(storage)}, .consoleLevel = 1};
    screen = (struct Collected){0};
    console = (struct LogConsole){.write = collectWrite, .context = &screen};
    logAddConsole(&log, &console);
    panicReport(&log, &(struct PanicReport){.message = "boom", .returnAddresses = FRAMES, .frameCount = 2});
    logWriteTo(&log, LOG_DEBUG, "after");
    CHECK(strstr(screen.text, "] after\n") != nullptr);
}

static struct Symbol symbolRoom[4];
static char symbolNames[64];
static struct SymbolTable symbols;

// Two functions: the first frame inside the one, the second at the other's end, as a call that is a function's last
// instruction returns to the next one's first byte.
static const struct SymbolTable *twoFunctions(void) {
    symbolsInit(&symbols, symbolRoom, 4, symbolNames, sizeof(symbolNames));
    symbolsAdd(&symbols, 0xffffffff80001200, 0x40, SYMBOL_FUNCTION, "runPanicTests", 13);
    symbolsAdd(&symbols, 0xffffffff800000f0, 0x10, SYMBOL_FUNCTION, "first", 5);
    symbolsFinish(&symbols);
    return &symbols;
}

// Linux's %pB: the return address less 1 looked up, so the second frame is first's, not whatever starts at its
// address; then name+0xoffset/0xsize, the offset of the address itself.
TEST(eachFrameIsNamedAsLinuxNamesIt) {
    const char *text = report(FRAMES, 2, twoFunctions());
    CHECK(strstr(text, "]  #0 ffffffff80001234 runPanicTests+0x34/0x40\n") != nullptr);
    CHECK(strstr(text, "]  #1 ffffffff80000100 first+0x10/0x10\n") != nullptr);
}

// An address no symbol holds keeps only its number.
TEST(aFrameNoSymbolHoldsHasNoName) {
    symbolsInit(&symbols, symbolRoom, 4, symbolNames, sizeof(symbolNames));
    symbolsAdd(&symbols, 0xffffffff80002000, 0x10, SYMBOL_FUNCTION, "elsewhere", 9);
    symbolsFinish(&symbols);
    const char *text = report(FRAMES, 2, &symbols);
    CHECK(strstr(text, "]  #0 ffffffff80001234\n") != nullptr);
    CHECK(strstr(text, "]  #1 ffffffff80000100\n") != nullptr);
}

// The other cores' lines, their NMI backtraces and anything their NMIs left, after the call stack and before
// Linux's "Shutting down cpus with NMI": Linux's panic_other_cpus_shutdown takes the backtraces before it stops them.
static void othersReport(struct Log *target) {
    logWriteTo(target, LOG_WARNING, "NMI backtrace for cpu 1");
}

TEST(theOtherCoresLinesComeAfterTheCallStack) {
    const char *text = reportWith(&(struct PanicReport){.message = "boom",
                                                        .returnAddresses = FRAMES,
                                                        .frameCount = 2,
                                                        .coresStoppedByNmi = true,
                                                        .others = othersReport});
    const char *others = strstr(text, "] NMI backtrace for cpu 1\n");
    REQUIRE(others != nullptr);
    CHECK(strstr(text, " #1 ") < others);
    CHECK(others < strstr(text, "] Shutting down cpus with NMI\n"));
}

static void ignore(void *, const char *, va_list) {}
static const struct SettingsReport QUIET = {.error = ignore, .notice = ignore};

static void apply(const char *line) {
    struct SettingsUnknown unknown;
    settingsApply(line, &panicInfoSettings, 1, &QUIET, &unknown);
}

// Linux's panic_print, a number (0x40 is SYS_INFO_ALL_BT), deprecated with an info line once, however often set.
TEST(panicPrintTakesLinuxsNumberAndSaysItIsDeprecated) {
    struct Collected said = {};
    struct LogConsole listener = {};
    collectFromNow(&kernelLog, &listener, &said);
    apply("panic_print=0x40");
    CHECK_EQUAL(panicSysInfo(), 0x40ul);
    apply("sysctl.kernel.panic_print=3");
    CHECK_EQUAL(panicSysInfo(), 3ul);
    logRemoveConsole(&kernelLog, &listener);
    // clang-format off
    const char *line = "] Kernel: The 'panic_print' parameter is now deprecated. Please use 'panic_sys_info' and "
                       "'panic_console_replay' instead.\n";
    // clang-format on
    const char *first = strstr(said.text, line);
    REQUIRE(first != nullptr);
    CHECK(strstr(first + 1, line) == nullptr);
    apply("panic_print=0");
}

// Linux's sys_info_parse_param: names, comma-separated, replacing what was set; unknown names ignored, and the list
// ends at the first empty name.
TEST(panicSysInfoTakesLinuxsNames) {
    apply("panic_print=0x1");
    apply("panic_sys_info=all_bt,mem");
    CHECK_EQUAL(panicSysInfo(), 0x42ul);
    apply("panic_sys_info=tasks,nonsense,blocked_tasks");
    CHECK_EQUAL(panicSysInfo(), 0x81ul);
    apply("panic_sys_info=timers,,locks");
    CHECK_EQUAL(panicSysInfo(), 0x4ul);
    apply("sysctl.kernel.panic_sys_info=ftrace");
    CHECK_EQUAL(panicSysInfo(), 0x10ul);
    apply("panic_sys_info=");
    CHECK_EQUAL(panicSysInfo(), 0ul);
}
