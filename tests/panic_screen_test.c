#include "log/console.h"
#include "log/log.h"
#include "log/panic.h"
#include "log/panic_screen.h"
#include "log_helpers.h"
#include "screen_helpers.h"
#include "test.h"

#include <string.h>

// The panic screen on a 160x192 screen: 20 columns and 12 rows of 8x16 cells, no margins. A 8x4 picture is drawn at
// scale 10 (a quarter of the height: 48 / 4 = 12; half the width: 80 / 8 = 10), 80x40 pixels, filling rows 1-3. Then
// a blank row, the title (row 5), the message (row 6), the gap's 3 blank rows (7-9), the log (row 10) and the blank
// row the log's last newline leaves. Taller screens keep the same picture (its width bounds the scale) and give the
// log more rows from row 10.

static constexpr size_t CELLS = 20 * 25;

static struct FakeScreen fake;
static struct Console console;
static struct ConsoleCell cells[CELLS];
static struct ConsoleCell shown[CELLS];
static char storage[4096];
static struct Log log;
static struct LogConsole screenConsole;
static struct Collected serial;
static struct LogConsole serialConsole;

static const struct PictureColour ORANGE[] = {{0xe0, 0x80, 0x20}};
// All orange but the top-left pixel, which is clear.
static const uint8_t PICTURE_PIXELS[8 * 4] = {0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
                                              1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
static const struct Picture PICTURE = {
    .width = 8, .height = 4, .colourCount = 1, .colours = ORANGE, .pixels = PICTURE_PIXELS};

static const struct PanicScreen PANIC_SCREEN = {.console = &console, .logConsole = &screenConsole, .picture = &PICTURE};

// A log with the serial and the screen as its consoles, on a width x height screen.
static void start(uint32_t width, uint32_t height) {
    REQUIRE_EQUAL(
        consoleInit(&console, fakeScreen(&fake, width, height, FAKE_RED_HIGH), &font8x16, cells, shown, CELLS), 0);
    log = (struct Log){.buffer = {.storage = storage, .size = sizeof(storage)},
                       .consoleLevel = LOG_CONSOLE_LEVEL_DEFAULT};
    serial = (struct Collected){0};
    serialConsole = (struct LogConsole){.write = collectWrite, .context = &serial};
    screenConsole = (struct LogConsole){
        .write = consoleLogWrite, .level = consoleLogLevel, .flush = consoleLogFlush, .context = &console};
    logAddConsole(&log, &serialConsole);
    logAddConsole(&log, &screenConsole);
}

static struct ConsoleCell cellAt(uint32_t column, uint32_t row) {
    return console.cells[(size_t)((console.firstRow + row) % console.rows) * console.columns + column];
}

// The row's characters, '?' for any past ASCII.
static const char *rowText(uint32_t row) {
    static char text[64];
    for (uint32_t column = 0; column < console.columns; column++) {
        uint32_t character = cellAt(column, row).character;
        text[column] = character < 0x80 ? (char)character : '?';
    }
    text[console.columns] = '\0';
    return text;
}

static bool anyRowHolds(const char *text) {
    for (uint32_t row = 0; row < console.rows; row++) {
        if (strstr(rowText(row), text) != nullptr) {
            return true;
        }
    }
    return false;
}

static const char BLANK_ROW[] = "                    ";

TEST(theTitleAndTheMessageAreCentredUnderThePicture) {
    start(160, 192);
    logWriteTo(&log, LOG_INFO, "a line");
    panicScreenShow(&PANIC_SCREEN, &log, "boom", 0, 0);
    for (uint32_t row = 0; row < 5; row++) {
        CHECK_EQUAL(rowText(row), BLANK_ROW);
    }
    CHECK_EQUAL(rowText(5), "   KERNEL PANIC!    ");
    CHECK_EQUAL(cellAt(3, 5).foreground, CONSOLE_BRIGHT_RED);
    CHECK_EQUAL(rowText(6), "        boom        ");
    CHECK_EQUAL(cellAt(8, 6).foreground, CONSOLE_WHITE);
    for (uint32_t row = 7; row < 10; row++) {
        CHECK_EQUAL(rowText(row), BLANK_ROW);
    }
}

// A log longer than the screen still leaves the gap's 3 blank rows under the message: room for the picture.
TEST(aLongLogStopsThreeBlankRowsUnderTheMessage) {
    start(160, 192);
    logWriteTo(&log, LOG_INFO, "l1");
    logWriteTo(&log, LOG_INFO, "l2");
    logWriteTo(&log, LOG_INFO, "l3");
    panicScreenShow(&PANIC_SCREEN, &log, "boom", 0, 0);
    CHECK_EQUAL(rowText(6), "        boom        ");
    for (uint32_t row = 7; row < 10; row++) {
        CHECK_EQUAL(rowText(row), BLANK_ROW);
    }
    CHECK_EQUAL(rowText(10), "[    0.000000] l3   ");
    CHECK_EQUAL(rowText(11), BLANK_ROW);
}

// Centred across the screen, from the second row; its clear pixels show the background the blank rows drew.
TEST(thePictureIsDrawnScaledInTheRowsKeptForIt) {
    start(160, 192);
    panicScreenShow(&PANIC_SCREEN, &log, "boom", 0, 0);
    uint32_t orange = screenColour(&console.screen, 0xe0, 0x80, 0x20);
    uint32_t background = console.palette[CONSOLE_BLACK];
    CHECK_EQUAL(fakePixel(&fake, 40, 16), background);
    CHECK_EQUAL(fakePixel(&fake, 49, 25), background);
    CHECK_EQUAL(fakePixel(&fake, 50, 16), orange);
    CHECK_EQUAL(fakePixel(&fake, 119, 55), orange);
    CHECK_EQUAL(fakePixel(&fake, 120, 55), background);
    CHECK_EQUAL(fakePixel(&fake, 119, 56), background);
    CHECK_EQUAL(fakePixel(&fake, 39, 30), background);
    CHECK_EQUAL(fakePixelsOtherThan(&fake, FAKE_SCREEN_UNTOUCHED), 160u * 192u);
}

// The newest lines, in their levels' colours, under the message; older ones and the skipped ones left out.
TEST(theNewestLinesFillTheRestLeavingOutTheSkippedOnes) {
    start(160, 224);
    logWriteTo(&log, LOG_INFO, "l1");
    logWriteTo(&log, LOG_INFO, "l2");
    logWriteTo(&log, LOG_WARNING, "l3");
    logWriteTo(&log, LOG_INFO, "l4");
    logWriteTo(&log, LOG_INFO, "cat");
    logWriteTo(&log, LOG_ERR, "l5");
    panicScreenShow(&PANIC_SCREEN, &log, "boom", 4, 5);
    CHECK_EQUAL(rowText(10), "[    0.000000] l3   ");
    CHECK_EQUAL(cellAt(0, 10).foreground, CONSOLE_YELLOW);
    CHECK_EQUAL(rowText(11), "[    0.000000] l4   ");
    CHECK_EQUAL(rowText(12), "[    0.000000] l5   ");
    CHECK_EQUAL(cellAt(0, 12).foreground, CONSOLE_RED);
    CHECK_EQUAL(rowText(13), BLANK_ROW);
    CHECK(!anyRowHolds("l2"));
    CHECK(!anyRowHolds("cat"));
}

// What the screen shows is drawn, and lines logged after it go to the other consoles only.
TEST(thePanicScreenTakesTheScreenFromTheLog) {
    start(160, 192);
    panicScreenShow(&PANIC_SCREEN, &log, "boom", 0, 0);
    CHECK(fakeShowsGlyph(&console.screen, 3 * 8, 5 * 16, &font8x16, fontGlyph(&font8x16, 'K'),
                         console.palette[CONSOLE_BRIGHT_RED], console.palette[CONSOLE_BLACK]));
    logWriteTo(&log, LOG_EMERG, "after");
    CHECK(!anyRowHolds("after"));
    CHECK(strstr(serial.text, "] after\n") != nullptr);
}

// A message past the row is cut to it, from its start.
TEST(aLongMessageIsCutToItsRow) {
    start(160, 192);
    panicScreenShow(&PANIC_SCREEN, &log, "0123456789abcdefghijKLMN", 0, 0);
    CHECK_EQUAL(rowText(6), "0123456789abcdefghij");
    CHECK_EQUAL(rowText(7), BLANK_ROW);
}

// 6 rows: the picture would take 2 of them (24 pixels: a quarter of 96 is 24, a scale of 6), leaving the log no
// row, so it is left out and the title comes on the second row. The gap shrinks to one row, so a log line still fits.
TEST(aScreenTooShortForThePictureHasNone) {
    start(160, 96);
    logWriteTo(&log, LOG_INFO, "l1");
    panicScreenShow(&PANIC_SCREEN, &log, "boom", 0, 0);
    CHECK_EQUAL(rowText(1), "   KERNEL PANIC!    ");
    CHECK_EQUAL(rowText(2), "        boom        ");
    CHECK_EQUAL(rowText(4), "[    0.000000] l1   ");
    uint32_t orange = screenColour(&console.screen, 0xe0, 0x80, 0x20);
    CHECK_EQUAL(fakePixelsOtherThan(&fake, orange), 160u * 96u);
}

static const uintptr_t FRAMES[] = {0xffffffff80001234, 0xffffffff80000100};

// The panic's report goes on the panic screen up to the call stack; the ASCII cat and the end line do not, as the
// picture stands for the one and the screen is no longer the log's for the other. The serial port gets every line.
// 25 rows: the log's 14 (rows 10-23) hold the end of the report's first line, the call stack's title and two frames
// (2 rows each), and the kernel's offset (6 rows), which a photo of a real machine's screen needs to name the frames.
TEST(aPanicShowsItsReportOnThePanicScreen) {
    start(160, 400);
    logWriteTo(&log, LOG_INFO, "before");
    panicReport(&log, &(struct PanicReport){
                          .message = "boom", .returnAddresses = FRAMES, .frameCount = 2, .screen = &PANIC_SCREEN});
    CHECK_EQUAL(rowText(6), "        boom        ");
    CHECK_EQUAL(rowText(11), "g: boom             ");
    CHECK_EQUAL(rowText(16), "[    0.000000]  #1 f");
    CHECK_EQUAL(rowText(17), "fffffff80000100     ");
    CHECK_EQUAL(rowText(18), "[    0.000000] Kerne");
    CHECK_EQUAL(rowText(19), "l Offset: 0x0 from 0");
    CHECK_EQUAL(rowText(23), "ffffffffffffff)     ");
    CHECK(!anyRowHolds("o.o"));
    CHECK(!anyRowHolds("end Kernel"));
    CHECK(strstr(serial.text, "( o.o )") != nullptr);
    CHECK(strstr(serial.text, "---[ end Kernel panic - not syncing: boom ]---\n") != nullptr);
}
