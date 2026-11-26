// Pictures for the screen, drawn as text in src/log/pictures/ and turned into C by tools/picture_build.py
// (docs/architecture/console.md): a few colours, each pixel one of them or clear.
#pragma once

#include <stdint.h>

// At most this many colours, so the screen converts them all first, on the stack.
static constexpr uint8_t PICTURE_COLOURS_MAX = 15;

struct PictureColour {
    uint8_t red;
    uint8_t green;
    uint8_t blue;
};

// Pixel (x, y) is pixels[y * width + x]: 0 is clear, n is colours[n - 1].
struct Picture {
    uint16_t width;
    uint16_t height;
    uint8_t colourCount;
    const struct PictureColour *colours;
    const uint8_t *pixels;
};

// The panic screen's cat pushing the kernel off a table, from src/log/pictures/panic_cat.picture.
extern const struct Picture panicCat;
