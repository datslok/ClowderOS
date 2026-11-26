#include "log/panic_screen.h"

// drm_panic's words (drivers/gpu/drm/drm_panic.c).
static const char TITLE[] = "KERNEL PANIC!";

// The rows besides the picture's: a blank one above it and one below, the title, the message, the gap, one line of
// the log at least, and the blank row the log's last newline leaves.
static constexpr uint32_t ROWS_BESIDES_PICTURE = 6 + PANIC_SCREEN_GAP_ROWS;

// The log's last line and the blank row its newline leaves, never blanked for the gap.
static constexpr uint32_t LOG_ROWS_MIN = 2;

static constexpr enum ConsoleColour BACKGROUND = CONSOLE_BLACK;

static uint32_t lesser(uint32_t a, uint32_t b) {
    return a < b ? a : b;
}

static uint32_t pictureScale(const struct Console *console, const struct Picture *picture) {
    if (picture == nullptr || picture->width == 0 || picture->height == 0) {
        return 0;
    }
    return lesser(console->screen.height / PANIC_SCREEN_PICTURE_HEIGHT_SHARE / picture->height,
                  console->screen.width / PANIC_SCREEN_PICTURE_WIDTH_SHARE / picture->width);
}

static bool isContinuation(char byte) {
    return ((uint8_t)byte & 0xC0) == 0x80;
}

// The bytes of text's first characters, at most columns of them: UTF-8's continuation bytes start none.
static size_t cutToColumns(const char *text, uint32_t columns, uint32_t *characters) {
    size_t length = 0;
    *characters = 0;
    while (text[length] != '\0') {
        if (!isContinuation(text[length])) {
            if (*characters == columns) {
                break;
            }
            (*characters)++;
        }
        length++;
    }
    return length;
}

static void writeCentred(struct Console *console, uint32_t row, const char *text, enum ConsoleColour colour) {
    uint32_t characters;
    size_t length = cutToColumns(text, console->columns, &characters);
    consoleMoveTo(console, (console->columns - characters) / 2, row);
    consoleSetColours(console, colour, BACKGROUND);
    consoleWrite(console, text, length);
}

// A row's worth of spaces, which ends at the row's last column without wrapping.
static void blankRows(struct Console *console, uint32_t first, uint32_t count) {
    consoleSetColours(console, CONSOLE_GREY, BACKGROUND);
    for (uint32_t row = first; row < first + count && row < console->rows; row++) {
        consoleMoveTo(console, 0, row);
        for (uint32_t column = 0; column < console->columns; column++) {
            consoleWrite(console, " ", 1);
        }
    }
}

// The log first, from the bottom row, so the newest lines end at the bottom and older ones scroll off the top; then
// the rows above them are blanked for the picture and the words.
void panicScreenShow(const struct PanicScreen *screen, struct Log *log, const char *message, uint64_t skipFrom,
                     uint64_t skipTo) {
    struct Console *console = screen->console;
    logRemoveConsole(log, screen->logConsole);
    uint32_t scale = pictureScale(console, screen->picture);
    uint32_t pictureRows = 0;
    if (scale != 0) {
        uint32_t height = screen->picture->height * scale;
        pictureRows = (height + console->font->height - 1) / console->font->height;
    }
    if (pictureRows + ROWS_BESIDES_PICTURE > console->rows) {
        scale = 0;
        pictureRows = 0;
    }
    consoleSetColours(console, CONSOLE_GREY, BACKGROUND);
    consoleClear(console);
    consoleMoveTo(console, 0, console->rows - 1);
    struct LogConsole replay = {.write = consoleLogWrite, .level = consoleLogLevel, .context = console};
    logReplay(log, &replay, skipFrom, skipTo);
    uint32_t titleRow = pictureRows == 0 ? 1 : pictureRows + 2;
    blankRows(console, 0, lesser(titleRow + 2 + PANIC_SCREEN_GAP_ROWS, console->rows - LOG_ROWS_MIN));
    writeCentred(console, titleRow, TITLE, CONSOLE_BRIGHT_RED);
    writeCentred(console, titleRow + 1, message, CONSOLE_WHITE);
    consoleFlush(console);
    if (scale != 0) {
        uint32_t width = screen->picture->width * scale;
        screenDrawPicture(&console->screen, (console->screen.width - width) / 2, console->top + console->font->height,
                          screen->picture, scale);
    }
}
