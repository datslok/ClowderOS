#include "log/console.h"

#include "lib/errno.h"
#include "log/log.h"

struct Rgb {
    uint8_t red;
    uint8_t green;
    uint8_t blue;
};

// Our own colours, picked to read on the near-black background; in ConsoleColour's order.
static const struct Rgb COLOURS[CONSOLE_COLOURS] = {
    {0x16, 0x16, 0x1d}, {0xd9, 0x4f, 0x4f}, {0x5f, 0xb8, 0x5f}, {0xe0, 0xb8, 0x46},
    {0x4f, 0x80, 0xd9}, {0xb8, 0x63, 0xc8}, {0x46, 0xb8, 0xc0}, {0xc8, 0xc8, 0xc8},
    {0x6e, 0x6e, 0x78}, {0xff, 0x6e, 0x6e}, {0x87, 0xe0, 0x87}, {0xff, 0xe0, 0x6e},
    {0x7a, 0xa6, 0xff}, {0xe0, 0x8c, 0xf0}, {0x6e, 0xe0, 0xe8}, {0xff, 0xff, 0xff},
};

static constexpr enum ConsoleColour DEFAULT_FOREGROUND = CONSOLE_GREY;
static constexpr enum ConsoleColour DEFAULT_BACKGROUND = CONSOLE_BLACK;

static struct ConsoleCell blankCell(const struct Console *console) {
    return (struct ConsoleCell){.character = ' ', .foreground = console->foreground, .background = console->background};
}

static struct ConsoleCell *textRow(struct Console *console, uint32_t row) {
    return &console->cells[(size_t)((console->firstRow + row) % console->rows) * console->columns];
}

int consoleInit(struct Console *console, const struct BootFramebuffer *framebuffer, const struct Font *font,
                struct ConsoleCell *cells, struct ConsoleCell *shown, size_t capacity) {
    struct Screen screen;
    screenInit(&screen, framebuffer);
    uint32_t columns = screen.width / font->width;
    uint32_t rows = screen.height / font->height;
    if (columns == 0 || rows == 0 || capacity == 0) {
        return -EINVAL;
    }
    columns = columns < capacity ? columns : (uint32_t)capacity;
    rows = (size_t)columns * rows <= capacity ? rows : (uint32_t)(capacity / columns);
    *console = (struct Console){
        .screen = screen,
        .font = font,
        .columns = columns,
        .rows = rows,
        .left = (screen.width - columns * font->width) / 2,
        .top = (screen.height - rows * font->height) / 2,
        .cells = cells,
        .shown = shown,
        .foreground = DEFAULT_FOREGROUND,
        .background = DEFAULT_BACKGROUND,
    };
    for (size_t colour = 0; colour < CONSOLE_COLOURS; colour++) {
        console->palette[colour] =
            screenColour(&screen, COLOURS[colour].red, COLOURS[colour].green, COLOURS[colour].blue);
    }
    // The screen starts all background, which is what blank cells show: nothing to draw for them.
    for (size_t index = 0; index < (size_t)columns * rows; index++) {
        cells[index] = blankCell(console);
        shown[index] = blankCell(console);
    }
    screenFill(&screen, 0, 0, screen.width, screen.height, console->palette[DEFAULT_BACKGROUND]);
    return 0;
}

void consoleClear(struct Console *console) {
    for (size_t index = 0; index < (size_t)console->columns * console->rows; index++) {
        console->cells[index] = blankCell(console);
    }
    console->column = 0;
    console->row = 0;
    console->decoder = (struct Utf8Decoder){};
}

void consoleMoveTo(struct Console *console, uint32_t column, uint32_t row) {
    console->column = column < console->columns ? column : console->columns - 1;
    console->row = row < console->rows ? row : console->rows - 1;
}

void consoleSetColours(struct Console *console, enum ConsoleColour foreground, enum ConsoleColour background) {
    console->foreground = foreground < CONSOLE_COLOURS ? foreground : DEFAULT_FOREGROUND;
    console->background = background < CONSOLE_COLOURS ? background : DEFAULT_BACKGROUND;
}

// The next row, scrolling at the bottom: the top row leaves and the new bottom row starts blank.
static void newLine(struct Console *console) {
    console->column = 0;
    if (console->row + 1 < console->rows) {
        console->row++;
        return;
    }
    console->firstRow = (console->firstRow + 1) % console->rows;
    struct ConsoleCell *bottom = textRow(console, console->row);
    for (uint32_t column = 0; column < console->columns; column++) {
        bottom[column] = blankCell(console);
    }
}

static void place(struct Console *console, uint32_t character) {
    if (console->column == console->columns) {
        newLine(console);
    }
    textRow(console, console->row)[console->column] = (struct ConsoleCell){
        .character = character,
        .foreground = console->foreground,
        .background = console->background,
    };
    console->column++;
}

// C0 and C1 controls and DEL: nothing to draw them with, and drawn as nothing they would hide what text holds.
static bool isControl(uint32_t character) {
    return character < 0x20 || (character >= 0x7F && character <= 0x9F);
}

static void put(struct Console *console, uint32_t character) {
    switch (character) {
    case '\n':
        newLine(console);
        return;
    case '\r':
        console->column = 0;
        return;
    case '\t':
        do {
            place(console, ' ');
        } while (console->column % CONSOLE_TAB_WIDTH != 0 && console->column < console->columns);
        return;
    default:
        place(console, isControl(character) ? UTF8_REPLACEMENT : character);
    }
}

void consoleWrite(struct Console *console, const char *text, size_t length) {
    for (size_t index = 0; index < length; index++) {
        uint32_t characters[2];
        size_t count = utf8Decode(&console->decoder, (uint8_t)text[index], characters);
        for (size_t character = 0; character < count; character++) {
            put(console, characters[character]);
        }
    }
}

static bool sameCell(struct ConsoleCell a, struct ConsoleCell b) {
    return a.character == b.character && a.foreground == b.foreground && a.background == b.background;
}

// Every cell compared, 8 bytes each (38,700 cells on 3440x1440 in 8x16): cheap beside drawing one glyph, so no
// dirty-row bookkeeping until a measurement asks for it.
void consoleFlush(struct Console *console) {
    for (uint32_t row = 0; row < console->rows; row++) {
        const struct ConsoleCell *text = textRow(console, row);
        struct ConsoleCell *shown = &console->shown[(size_t)row * console->columns];
        for (uint32_t column = 0; column < console->columns; column++) {
            if (sameCell(text[column], shown[column])) {
                continue;
            }
            screenDrawGlyph(&console->screen, console->left + column * console->font->width,
                            console->top + row * console->font->height, console->font,
                            fontGlyph(console->font, text[column].character), console->palette[text[column].foreground],
                            console->palette[text[column].background]);
            shown[column] = text[column];
        }
    }
}

void consoleLogWrite(void *context, const char *text, size_t length) {
    consoleWrite(context, text, length);
}

// Each level's colour, as Managarm's screen colours its log: the worse, the redder.
static enum ConsoleColour levelColour(int level) {
    switch (level) {
    case LOG_EMERG:
    case LOG_ALERT:
    case LOG_CRIT:
        return CONSOLE_BRIGHT_RED;
    case LOG_ERR:
        return CONSOLE_RED;
    case LOG_WARNING:
        return CONSOLE_YELLOW;
    case LOG_NOTICE:
        return CONSOLE_WHITE;
    case LOG_DEBUG:
        return CONSOLE_DARK_GREY;
    default:
        return DEFAULT_FOREGROUND;
    }
}

void consoleLogLevel(void *context, int level) {
    consoleSetColours(context, levelColour(level), DEFAULT_BACKGROUND);
}

void consoleLogFlush(void *context) {
    consoleFlush(context);
}

void consoleMoveScreen(struct Console *console, ptrdiff_t offset) {
    screenMove(&console->screen, offset);
}
