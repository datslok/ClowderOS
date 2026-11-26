#include "lib/errno.h"
#include "log/console.h"
#include "log/log.h"
#include "screen_helpers.h"
#include "test.h"

#include <string.h>

static constexpr size_t CELLS = 64;

static struct FakeScreen fake;
static struct Console console;
static struct ConsoleCell cells[CELLS];
static struct ConsoleCell shown[CELLS];

// A console on a 70x40 screen: 8 columns and 2 rows of 8x16 cells, the grid 3 pixels in from the left, 4 down.
static struct Console *smallConsole(void) {
    REQUIRE_EQUAL(consoleInit(&console, fakeScreen(&fake, 70, 40, FAKE_RED_HIGH), &font8x16, cells, shown, CELLS), 0);
    return &console;
}

static void write(struct Console *on, const char *text) {
    consoleWrite(on, text, strlen(text));
}

static struct ConsoleCell cellAt(const struct Console *on, uint32_t column, uint32_t row) {
    return on->cells[(size_t)((on->firstRow + row) % on->rows) * on->columns + column];
}

// The row's characters as text, ASCII only, trailing blanks kept.
static const char *rowText(const struct Console *on, uint32_t row) {
    static char text[CELLS + 1];
    for (uint32_t column = 0; column < on->columns; column++) {
        text[column] = (char)cellAt(on, column, row).character;
    }
    text[on->columns] = '\0';
    return text;
}

static bool shows(const struct Console *on, uint32_t column, uint32_t row, uint32_t character,
                  enum ConsoleColour foreground, enum ConsoleColour background) {
    return fakeShowsGlyph(&on->screen, on->left + column * 8, on->top + row * 16, on->font,
                          fontGlyph(on->font, character), on->palette[foreground], on->palette[background]);
}

TEST(theConsoleFillsTheScreenAndCentresItsGrid) {
    struct Console *on = smallConsole();
    CHECK_EQUAL(on->columns, 8u);
    CHECK_EQUAL(on->rows, 2u);
    CHECK_EQUAL(on->left, 3u);
    CHECK_EQUAL(on->top, 4u);
    CHECK_EQUAL(fakePixelsOtherThan(&fake, on->palette[CONSOLE_BLACK]), 0u);
    CHECK(fakePaddingUntouched(&fake));
    CHECK_EQUAL(rowText(on, 0), "        ");
}

TEST(textIsDrawnOnlyWhenFlushed) {
    struct Console *on = smallConsole();
    write(on, "Hi");
    CHECK_EQUAL(rowText(on, 0), "Hi      ");
    CHECK_EQUAL(fakePixelsOtherThan(&fake, on->palette[CONSOLE_BLACK]), 0u);
    consoleFlush(on);
    CHECK(shows(on, 0, 0, 'H', CONSOLE_GREY, CONSOLE_BLACK));
    CHECK(shows(on, 1, 0, 'i', CONSOLE_GREY, CONSOLE_BLACK));
    CHECK(fakePaddingUntouched(&fake));
}

// A row exactly full stays put until the next character, so a newline after it leaves no empty row.
TEST(aFullRowWrapsWhenTheNextCharacterComes) {
    struct Console *on = smallConsole();
    write(on, "ABCDEFGH");
    CHECK_EQUAL(on->row, 0u);
    write(on, "\nI");
    CHECK_EQUAL(rowText(on, 1), "I       ");
    on = smallConsole();
    write(on, "ABCDEFGHI");
    CHECK_EQUAL(rowText(on, 0), "ABCDEFGH");
    CHECK_EQUAL(rowText(on, 1), "I       ");
}

// A newline on the last row moves the text up a row and starts a blank one; the screen follows at the flush,
// cells that turned blank included.
TEST(aNewLineOnTheLastRowScrolls) {
    struct Console *on = smallConsole();
    write(on, "first\nsecond");
    consoleFlush(on);
    write(on, "\nab");
    CHECK_EQUAL(rowText(on, 0), "second  ");
    CHECK_EQUAL(rowText(on, 1), "ab      ");
    consoleFlush(on);
    CHECK(shows(on, 0, 0, 's', CONSOLE_GREY, CONSOLE_BLACK));
    CHECK(shows(on, 5, 0, 'd', CONSOLE_GREY, CONSOLE_BLACK));
    CHECK(shows(on, 1, 1, 'b', CONSOLE_GREY, CONSOLE_BLACK));
    CHECK(shows(on, 2, 1, ' ', CONSOLE_GREY, CONSOLE_BLACK));
    CHECK(shows(on, 5, 1, ' ', CONSOLE_GREY, CONSOLE_BLACK));
}

// A cell the flush finds unchanged is not drawn again: a mark planted in it survives.
TEST(unchangedCellsAreNotDrawnAgain) {
    struct Console *on = smallConsole();
    write(on, "AB");
    consoleFlush(on);
    fake.pixels[(on->top + 1) * fake.stride + on->left + 1] = 0x123456;
    write(on, "\rAC");
    consoleFlush(on);
    CHECK_EQUAL(fakePixel(&fake, on->left + 1, on->top + 1), 0x123456u);
    CHECK(shows(on, 1, 0, 'C', CONSOLE_GREY, CONSOLE_BLACK));
}

// A screen with more cells than the room given gets a smaller grid, centred.
TEST(aScreenPastTheRoomGivenGetsACentredGrid) {
    CHECK_EQUAL(consoleInit(&console, fakeScreen(&fake, 70, 40, FAKE_RED_HIGH), &font8x16, cells, shown, 6), 0);
    CHECK_EQUAL(console.columns, 6u);
    CHECK_EQUAL(console.rows, 1u);
    CHECK_EQUAL(console.left, 11u);
    CHECK_EQUAL(console.top, 12u);
    CHECK_EQUAL(consoleInit(&console, fakeScreen(&fake, 70, 40, FAKE_RED_HIGH), &font8x16, cells, shown, 12), 0);
    CHECK_EQUAL(console.columns, 8u);
    CHECK_EQUAL(console.rows, 1u);
}

TEST(aScreenSmallerThanACellHasNoConsole) {
    CHECK_EQUAL(consoleInit(&console, fakeScreen(&fake, 7, 40, FAKE_RED_HIGH), &font8x16, cells, shown, CELLS),
                -EINVAL);
    CHECK_EQUAL(consoleInit(&console, fakeScreen(&fake, 70, 15, FAKE_RED_HIGH), &font8x16, cells, shown, CELLS),
                -EINVAL);
    CHECK_EQUAL(consoleInit(&console, fakeScreen(&fake, 70, 40, FAKE_RED_HIGH), &font8x16, cells, shown, 0), -EINVAL);
    CHECK_EQUAL(fakePixelsOtherThan(&fake, FAKE_SCREEN_UNTOUCHED), 0u);
}

// UTF-8 in, characters kept; one the font lacks (U+4E2D) shows U+FFFD's glyph; bad bytes and controls become U+FFFD.
TEST(textIsDecodedAsUtf8) {
    struct Console *on = smallConsole();
    write(on, "\xE4\xB8\xAD\x01\xFF\x7F");
    consoleWrite(on, "\xC3", 1);
    consoleWrite(on, "\xA6", 1);
    CHECK_EQUAL(cellAt(on, 0, 0).character, 0x4E2Du);
    CHECK_EQUAL(cellAt(on, 1, 0).character, UTF8_REPLACEMENT);
    CHECK_EQUAL(cellAt(on, 2, 0).character, UTF8_REPLACEMENT);
    CHECK_EQUAL(cellAt(on, 3, 0).character, UTF8_REPLACEMENT);
    CHECK_EQUAL(cellAt(on, 4, 0).character, 0xE6u);
    CHECK_EQUAL(cellAt(on, 5, 0).character, (uint32_t)' ');
    consoleFlush(on);
    CHECK(shows(on, 0, 0, UTF8_REPLACEMENT, CONSOLE_GREY, CONSOLE_BLACK));
    CHECK(shows(on, 4, 0, 0xE6, CONSOLE_GREY, CONSOLE_BLACK));
}

// A tab fills to the next multiple of 8, at least one space, and never wraps by itself.
TEST(tabsStopEveryEightColumns) {
    REQUIRE_EQUAL(consoleInit(&console, fakeScreen(&fake, 140, 40, FAKE_RED_HIGH), &font8x16, cells, shown, CELLS), 0);
    REQUIRE_EQUAL(console.columns, 17u);
    write(&console, "a\tb");
    CHECK_EQUAL(cellAt(&console, 8, 0).character, (uint32_t)'b');
    CHECK_EQUAL(console.column, 9u);
    write(&console, "\t\t");
    CHECK_EQUAL(console.column, 17u);
    CHECK_EQUAL(console.row, 0u);
    write(&console, "x");
    CHECK_EQUAL(cellAt(&console, 0, 1).character, (uint32_t)'x');
}

TEST(coloursApplyToLaterCharacters) {
    struct Console *on = smallConsole();
    write(on, "a");
    consoleSetColours(on, CONSOLE_BRIGHT_RED, CONSOLE_BLUE);
    write(on, "b");
    consoleSetColours(on, CONSOLE_COLOURS, (enum ConsoleColour)200);
    write(on, "c");
    consoleFlush(on);
    CHECK(shows(on, 0, 0, 'a', CONSOLE_GREY, CONSOLE_BLACK));
    CHECK(shows(on, 1, 0, 'b', CONSOLE_BRIGHT_RED, CONSOLE_BLUE));
    CHECK(shows(on, 2, 0, 'c', CONSOLE_GREY, CONSOLE_BLACK));
    CHECK(on->palette[CONSOLE_BRIGHT_RED] != on->palette[CONSOLE_BLUE]);
}

// On a panel turned 90 degrees the upright picture is 70x40, so the same grid as unturned.
TEST(aTurnedPanelGetsTheUprightGrid) {
    struct BootFramebuffer *framebuffer = fakeScreen(&fake, 40, 70, FAKE_RED_HIGH);
    framebuffer->rotation = BOOT_ROTATION_90;
    REQUIRE_EQUAL(consoleInit(&console, framebuffer, &font8x16, cells, shown, CELLS), 0);
    CHECK_EQUAL(console.columns, 8u);
    CHECK_EQUAL(console.rows, 2u);
    write(&console, "Hi");
    consoleFlush(&console);
    CHECK(shows(&console, 0, 0, 'H', CONSOLE_GREY, CONSOLE_BLACK));
    CHECK(fakePaddingUntouched(&fake));
}

// As a log console: each line in its level's colour, as Managarm's screen colours them. Emergencies to critical
// bright red, errors red, warnings yellow, notices white, information grey, debugging dark grey.
TEST(asALogConsoleEachLineTakesItsLevelsColour) {
    const int levels[] = {LOG_EMERG, LOG_ALERT, LOG_CRIT, LOG_ERR, LOG_WARNING, LOG_NOTICE, LOG_INFO, LOG_DEBUG, 99};
    const enum ConsoleColour colours[] = {CONSOLE_BRIGHT_RED, CONSOLE_BRIGHT_RED, CONSOLE_BRIGHT_RED,
                                          CONSOLE_RED,        CONSOLE_YELLOW,     CONSOLE_WHITE,
                                          CONSOLE_GREY,       CONSOLE_DARK_GREY,  CONSOLE_GREY};
    for (size_t index = 0; index < sizeof levels / sizeof levels[0]; index++) {
        struct Console *on = smallConsole();
        consoleLogLevel(on, levels[index]);
        consoleLogWrite(on, "x", 1);
        CHECK_EQUAL(cellAt(on, 0, 0).foreground, colours[index]);
        CHECK_EQUAL(cellAt(on, 0, 0).background, CONSOLE_BLACK);
    }
}

// Through a real log: the ring's earlier lines replay when the console is added, drawn at the pass's end.
TEST(asALogConsoleTheScreenShowsTheLog) {
    static char storage[512];
    struct Log log = {.buffer = {.storage = storage, .size = sizeof(storage)},
                      .consoleLevel = LOG_CONSOLE_LEVEL_DEFAULT};
    logWriteTo(&log, LOG_WARNING, "w");
    REQUIRE_EQUAL(consoleInit(&console, fakeScreen(&fake, 160, 64, FAKE_RED_HIGH), &font8x16, cells, shown, CELLS), 0);
    struct LogConsole logConsole = {
        .write = consoleLogWrite, .level = consoleLogLevel, .flush = consoleLogFlush, .context = &console};
    logAddConsole(&log, &logConsole);
    CHECK(shows(&console, 15, 0, 'w', CONSOLE_YELLOW, CONSOLE_BLACK));
    logWriteTo(&log, LOG_INFO, "i");
    CHECK(shows(&console, 15, 1, 'i', CONSOLE_GREY, CONSOLE_BLACK));
    CHECK(shows(&console, 0, 1, '[', CONSOLE_GREY, CONSOLE_BLACK));
}

// Every cell blank in the current colours, the cursor at the top left, a half-read UTF-8 character forgotten; the
// screen changes at the next flush.
TEST(clearingBlanksTheTextAndStartsAtTheTop) {
    struct Console *on = smallConsole();
    write(on, "abcdefgh\nijk");
    consoleFlush(on);
    consoleWrite(on, "\xC3", 1);
    consoleSetColours(on, CONSOLE_WHITE, CONSOLE_BLUE);
    consoleClear(on);
    CHECK_EQUAL(rowText(on, 0), "        ");
    CHECK_EQUAL(cellAt(on, 3, 1).background, CONSOLE_BLUE);
    write(on, "Z");
    CHECK_EQUAL(rowText(on, 0), "Z       ");
    CHECK_EQUAL(rowText(on, 1), "        ");
    consoleFlush(on);
    CHECK(shows(on, 0, 0, 'Z', CONSOLE_WHITE, CONSOLE_BLUE));
    CHECK(shows(on, 1, 1, ' ', CONSOLE_WHITE, CONSOLE_BLUE));
}

// The next character goes at the column and row given, kept inside the grid.
TEST(theCursorMovesWhereItIsSent) {
    struct Console *on = smallConsole();
    write(on, "ab");
    consoleMoveTo(on, 5, 1);
    write(on, "xy");
    CHECK_EQUAL(rowText(on, 0), "ab      ");
    CHECK_EQUAL(rowText(on, 1), "     xy ");
    consoleMoveTo(on, 0, 0);
    write(on, "c");
    CHECK_EQUAL(rowText(on, 0), "cb      ");
    consoleMoveTo(on, 99, 98);
    CHECK_EQUAL(on->column, 7u);
    CHECK_EQUAL(on->row, 1u);
    write(on, "Q");
    CHECK_EQUAL(rowText(on, 1), "     xyQ");
}

// The screen's pixels reached at another address (the kernel's own mapping after the switch): drawing goes there,
// the old address untouched.
TEST(aMovedScreenIsDrawnAtItsNewAddress) {
    struct Console *on = smallConsole();
    static struct FakeScreen moved;
    moved = fake;
    consoleMoveScreen(on, (char *)moved.pixels - (char *)fake.pixels);
    write(on, "Hi");
    consoleFlush(on);
    CHECK(shows(on, 0, 0, 'H', CONSOLE_GREY, CONSOLE_BLACK));
    CHECK(fakePixelsOtherThan(&moved, on->palette[CONSOLE_BLACK]) > 0);
    CHECK_EQUAL(fakePixelsOtherThan(&fake, on->palette[CONSOLE_BLACK]), 0u);
}
