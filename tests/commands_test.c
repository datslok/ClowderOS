#include "lib/commands.h"
#include "lib/errno.h"
#include "test.h"

#include <string.h>

// Each byte of text taken in turn; whether the last ended a line.
static bool takeText(struct CommandLine *line, const char *text) {
    bool ended = false;
    for (; *text != '\0'; text++) {
        ended = commandLineTake(line, (uint8_t)*text);
    }
    return ended;
}

TEST(printableBytesBuildALineThatEndsAtEnter) {
    struct CommandLine line = {};
    CHECK(!takeText(&line, "memory"));
    CHECK(commandLineTake(&line, '\r'));
    CHECK_EQUAL(line.text, "memory");
    CHECK_EQUAL(line.state, COMMAND_LINE_GOOD);
}

// A terminal sends Enter as CR, a pipe as LF, Windows as CR LF: the LF after a CR ends an empty line, ignored.
TEST(crLfAndCrLfEachEndOneLine) {
    struct CommandLine line = {};
    CHECK(takeText(&line, "a\n"));
    commandLineClear(&line);
    CHECK(takeText(&line, "b\r"));
    commandLineClear(&line);
    CHECK(!commandLineTake(&line, '\n'));
    CHECK(takeText(&line, "c\r"));
    CHECK_EQUAL(line.text, "c");
}

// Backspace and DEL (what most terminals send for the key) take the last byte back; nothing on an empty line.
TEST(backspaceTakesTheLastByteBack) {
    struct CommandLine line = {};
    CHECK(takeText(&line, "\bmemx\by\x7fory\r"));
    CHECK_EQUAL(line.text, "memory");
}

// An escape (an arrow key's ESC [ A), a control byte or a byte past ASCII spoils the line until its end.
TEST(aByteThatIsNotPlainTextSpoilsTheLine) {
    struct CommandLine line = {};
    CHECK(takeText(&line, "mem\x1b[Aory\r"));
    CHECK_EQUAL(line.state, COMMAND_LINE_NOT_TEXT);
    commandLineClear(&line);
    CHECK(takeText(&line, "help\r"));
    CHECK_EQUAL(line.state, COMMAND_LINE_GOOD);
    commandLineClear(&line);
    CHECK(takeText(&line, "\xc3\xa6\r"));
    CHECK_EQUAL(line.state, COMMAND_LINE_NOT_TEXT);
}

// A bad byte from the chip (a framing error, a break) spoils the line as a byte not text does.
TEST(aBadByteSpoilsTheLine) {
    struct CommandLine line = {};
    takeText(&line, "he");
    commandLineSpoil(&line);
    CHECK(takeText(&line, "lp\r"));
    CHECK_EQUAL(line.state, COMMAND_LINE_NOT_TEXT);
}

// Past COMMAND_LINE_MAX bytes the rest is dropped and the line is refused whole, not cut short and run.
TEST(anOverlongLineIsRefusedWhole) {
    struct CommandLine line = {};
    for (size_t index = 0; index < COMMAND_LINE_MAX; index++) {
        commandLineTake(&line, 'a');
    }
    CHECK_EQUAL(line.state, COMMAND_LINE_GOOD);
    commandLineTake(&line, 'a');
    CHECK(commandLineTake(&line, '\r'));
    CHECK_EQUAL(line.state, COMMAND_LINE_TOO_LONG);
    CHECK_EQUAL(line.length, COMMAND_LINE_MAX);
}

// What the fake commands saw.
static const char *ranName;
static char ranArguments[COMMAND_LINE_MAX + 1];

static void runFake(const char *name, const char *arguments) {
    ranName = name;
    strcpy(ranArguments, arguments);
}

static void runMemory(const char *arguments) {
    runFake("memory", arguments);
}

static void runSettings(const char *arguments) {
    runFake("settings", arguments);
}

static const struct Command COMMANDS[] = {
    {.name = "memory", .help = "the memory's use", .run = runMemory},
    {.name = "settings", .arguments = "[name]", .help = "the settings' values", .run = runSettings},
};

static int runText(const char *text) {
    ranName = nullptr;
    ranArguments[0] = '\0';
    struct CommandLine line = {};
    takeText(&line, text);
    return commandRun(&line, COMMANDS, sizeof(COMMANDS) / sizeof(COMMANDS[0]));
}

// The first word names the command; spaces around it are skipped, the rest is its arguments.
TEST(theFirstWordPicksTheCommand) {
    CHECK_EQUAL(runText("  memory  \r"), 0);
    CHECK_EQUAL(ranName, "memory");
    CHECK_EQUAL(ranArguments, "");
    CHECK_EQUAL(runText("settings  panic \r"), 0);
    CHECK_EQUAL(ranName, "settings");
    CHECK_EQUAL(ranArguments, "panic ");
}

// A word matching only the start of a name is not the command.
TEST(anUnknownCommandIsRefused) {
    CHECK_EQUAL(runText("mem\r"), -ENOENT);
    CHECK_EQUAL(runText("memoryx\r"), -ENOENT);
    CHECK_EQUAL(ranName, (const char *)nullptr);
}

TEST(argumentsToACommandTakingNoneAreRefused) {
    CHECK_EQUAL(runText("memory all\r"), -E2BIG);
    CHECK_EQUAL(ranName, (const char *)nullptr);
}

TEST(aSpoiledOrOverlongLineRunsNothing) {
    CHECK_EQUAL(runText("memory\x01\r"), -EILSEQ);
    char overlong[COMMAND_LINE_MAX + 3];
    memset(overlong, 'a', COMMAND_LINE_MAX + 1);
    strcpy(overlong + COMMAND_LINE_MAX + 1, "\r");
    CHECK_EQUAL(runText(overlong), -ENAMETOOLONG);
    CHECK_EQUAL(ranName, (const char *)nullptr);
}

// An empty line, or spaces only, never reaches commandRun as ended; given one, nothing runs.
TEST(aBlankLineRunsNothing) {
    struct CommandLine line = {};
    CHECK(!takeText(&line, "   \r"));
    CHECK_EQUAL(runText("\r"), -ENOENT);
}
