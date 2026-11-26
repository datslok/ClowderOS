// The screen console: text kept as a grid of cells in RAM, drawn on the screen only where it differs from what is
// already shown, so the screen is never read back and an unchanged cell costs nothing (docs/research/CONSOLE.md).
#pragma once

#include "boot/boot.h"
#include "lib/utf8.h"
#include "log/font.h"
#include "log/screen.h"

#include <stddef.h>
#include <stdint.h>

// The 16 colours, in the order of the ANSI terminal's, so escape codes can name them later.
enum ConsoleColour : uint8_t {
    CONSOLE_BLACK,
    CONSOLE_RED,
    CONSOLE_GREEN,
    CONSOLE_YELLOW,
    CONSOLE_BLUE,
    CONSOLE_MAGENTA,
    CONSOLE_CYAN,
    CONSOLE_GREY,
    CONSOLE_DARK_GREY,
    CONSOLE_BRIGHT_RED,
    CONSOLE_BRIGHT_GREEN,
    CONSOLE_BRIGHT_YELLOW,
    CONSOLE_BRIGHT_BLUE,
    CONSOLE_BRIGHT_MAGENTA,
    CONSOLE_BRIGHT_CYAN,
    CONSOLE_WHITE,
    CONSOLE_COLOURS,
};

// A character and its colours: 8 bytes.
struct ConsoleCell {
    uint32_t character;
    enum ConsoleColour foreground;
    enum ConsoleColour background;
};

// Tabs stop every 8 columns, as a terminal's.
static constexpr uint32_t CONSOLE_TAB_WIDTH = 8;

struct Console {
    struct Screen screen;
    const struct Font *font;
    uint32_t columns;
    uint32_t rows;
    // The grid's top-left pixel: the grid is centred, the margins left in the background colour.
    uint32_t left;
    uint32_t top;
    // The text, rows * columns cells: row r of the text is ring row (firstRow + r) % rows, so a scroll moves one
    // index, not the cells.
    struct ConsoleCell *cells;
    uint32_t firstRow;
    // What the screen shows, row r at r * columns: a cell is drawn only when the text differs from it.
    struct ConsoleCell *shown;
    // Where the next character goes; column == columns means the row is full, wrapped when the next character comes,
    // so a line exactly as wide as the screen leaves no empty row.
    uint32_t column;
    uint32_t row;
    enum ConsoleColour foreground;
    enum ConsoleColour background;
    struct Utf8Decoder decoder;
    uint32_t palette[CONSOLE_COLOURS];
};

// Sets up a console on a framebuffer bootCheck passed, with room for capacity cells in each of cells and shown; a
// screen with more cells than that gets a centred grid of at most capacity. Fills the screen with the background.
// 0, or -EINVAL when not one cell fits.
int consoleInit(struct Console *console, const struct BootFramebuffer *framebuffer, const struct Font *font,
                struct ConsoleCell *cells, struct ConsoleCell *shown, size_t capacity);

// Adds UTF-8 text to the grid, scrolling as rows fill; draws nothing until consoleFlush. A bad byte, or a control
// character other than newline, carriage return and tab, shows as U+FFFD.
void consoleWrite(struct Console *console, const char *text, size_t length);

// Draws every cell that differs from what the screen shows.
void consoleFlush(struct Console *console);

// The screen's pixels now reached offset bytes away (screenMove); what it shows is unchanged, so nothing is redrawn.
void consoleMoveScreen(struct Console *console, ptrdiff_t offset);

// Every cell blank in the current colours and the cursor at the top left, for the panic screen; drawn at the next
// flush.
void consoleClear(struct Console *console);

// The next character goes at this column and row, each kept inside the grid.
void consoleMoveTo(struct Console *console, uint32_t column, uint32_t row);

// The colours of the characters written from now on.
void consoleSetColours(struct Console *console, enum ConsoleColour foreground, enum ConsoleColour background);

// The kernel's room for its console: 8x16 cells on an 8K screen (7680x4320), 259,200, about 2 MiB for each of the
// two grids. A bigger screen gets a centred grid, as FreeBSD's vt; sized to the screen once phase 2 has an allocator.
static constexpr size_t CONSOLE_KERNEL_CELLS = (7680 / 8) * (4320 / 16);

// The console as a log console (log/log.h), its context the console: the text, each line's level as its colour,
// and the pass's end as a flush, so a batch of lines scrolls and draws once.
void consoleLogWrite(void *context, const char *text, size_t length);
void consoleLogLevel(void *context, int level);
void consoleLogFlush(void *context);
