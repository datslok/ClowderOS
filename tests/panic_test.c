#include <string.h>

#include "log/panic.h"
#include "log_helpers.h"
#include "test.h"

// What a panic prints, in Linux's order (kernel/panic.c): the message as Linux words it, the call stack, the end
// marker; the cat between the message and the stack.

static char storage[16384];
static struct Log log;
static struct Collected screen;
static struct LogConsole console;

static const uintptr_t FRAMES[] = {0xffffffff80001234, 0xffffffff80000100};

static const char *report(const uintptr_t *frames, size_t count) {
    log = (struct Log){.buffer = {.storage = storage, .size = sizeof(storage)},
                       .consoleLevel = LOG_CONSOLE_LEVEL_DEFAULT};
    screen = (struct Collected){0};
    console = (struct LogConsole){.write = collectWrite, .context = &screen};
    logAddConsole(&log, &console);
    panicReport(&log, "boom", frames, count, nullptr);
    return screen.text;
}

TEST(aPanicSaysLinuxsWordsFirstAndLast) {
    const char *text = report(FRAMES, 2);
    CHECK(strncmp(text, "[    0.000000] Kernel panic - not syncing: boom\n", 48) == 0);
    const char *end = "[    0.000000] ---[ end Kernel panic - not syncing: boom ]---\n";
    CHECK_EQUAL(text + strlen(text) - strlen(end), end);
}

// Raw addresses, nearest first, numbered: build/whisker.elf turns them into names (docs/architecture/log.md).
TEST(theCallStackListsEachReturnAddress) {
    const char *text = report(FRAMES, 2);
    const char *lines[] = {"] Call trace:\n", "]  #0 ffffffff80001234\n", "]  #1 ffffffff80000100\n", "] ---[ end"};
    const char *at = text;
    for (size_t line = 0; line < sizeof(lines) / sizeof(lines[0]); line++) {
        at = strstr(at, lines[line]);
        REQUIRE(at != nullptr);
    }
}

TEST(aStackWithNoFramesSaysSo) {
    const char *text = report(FRAMES, 0);
    CHECK(strstr(text, "] Call trace: none found\n[    0.000000] ---[ end") != nullptr);
    CHECK(strstr(text, " #0 ") == nullptr);
}

// The cat pushing the kernel off the table, between the message and the stack.
TEST(theCatComesBetweenTheMessageAndTheStack) {
    const char *text = report(FRAMES, 2);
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
    report(FRAMES, 2);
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
    panicReport(&log, "boom", FRAMES, 2, nullptr);
    logWriteTo(&log, LOG_DEBUG, "after");
    CHECK(strstr(screen.text, "] after\n") != nullptr);
}
