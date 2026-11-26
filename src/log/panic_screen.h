// The panic screen: the screen taken from the log and drawn once, as Linux's drm_panic (docs/research/CONSOLE.md).
// From the top: a blank row, the cat pushing the kernel off a table, a blank row, "KERNEL PANIC!", the reason, the
// gap's blank rows, then as many of the log's newest lines as fit, in their levels' colours.
#pragma once

#include "log/console.h"
#include "log/log.h"
#include "log/picture.h"

#include <stdint.h>

struct PanicScreen {
    struct Console *console;
    // The console's place on the log: taken off it, so no line draws over the panic screen.
    struct LogConsole *logConsole;
    const struct Picture *picture;
};

// The picture's room: at most a quarter of the screen's height and half its width, at a whole scale.
static constexpr uint32_t PANIC_SCREEN_PICTURE_HEIGHT_SHARE = 4;
static constexpr uint32_t PANIC_SCREEN_PICTURE_WIDTH_SHARE = 2;

// The blank rows kept between the reason and the log however long the log, room for the picture (the user's choice,
// Nov 26, 2026). A screen too short for them and one line of the log keeps fewer.
static constexpr uint32_t PANIC_SCREEN_GAP_ROWS = 3;

// Draws the panic screen for message, the log's lines numbered skipFrom up to skipTo left out (the ASCII cat). No
// lock and no allocation: it writes on the console's own grid, which the log no longer reaches. A screen too short
// for the picture and one line of the log gets no picture.
void panicScreenShow(const struct PanicScreen *screen, struct Log *log, const char *message, uint64_t skipFrom,
                     uint64_t skipTo);
