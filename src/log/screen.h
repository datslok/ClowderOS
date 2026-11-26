// Drawing on the screen Limine handed over: whole pixels and glyphs, written and never read back, as reading
// write-combined memory is slow (docs/research/CONSOLE.md). Coordinates are the upright picture's, whatever the
// panel's rotation.
#pragma once

#include "boot/boot.h"
#include "log/font.h"
#include "log/picture.h"

#include <stddef.h>
#include <stdint.h>

// Pixel (x, y) of the upright picture is at origin + x * stepX + y * stepY, so one loop draws all four rotations.
struct Screen {
    uint8_t *origin;
    ptrdiff_t stepX;
    ptrdiff_t stepY;
    uint32_t width;
    uint32_t height;
    uint8_t redSize;
    uint8_t redShift;
    uint8_t greenSize;
    uint8_t greenShift;
    uint8_t blueSize;
    uint8_t blueShift;
};

// For a framebuffer bootCheck passed: 32-bit pixels on 4-byte boundaries, each colour 1 to 8 bits.
void screenInit(struct Screen *screen, const struct BootFramebuffer *framebuffer);

// The same pixels reached offset bytes away, as when the kernel maps the framebuffer at an address of its own.
void screenMove(struct Screen *screen, ptrdiff_t offset);

// A colour of 8 bits a channel as the screen's pixel, each channel cut to its size and placed at its shift.
uint32_t screenColour(const struct Screen *screen, uint8_t red, uint8_t green, uint8_t blue);

// Fills a rectangle, cut to the screen.
void screenFill(const struct Screen *screen, uint32_t x, uint32_t y, uint32_t width, uint32_t height, uint32_t pixel);

// Draws a glyph with its top-left pixel at (x, y), every pixel foreground or background; a glyph not wholly on the
// screen is not drawn.
void screenDrawGlyph(const struct Screen *screen, uint32_t x, uint32_t y, const struct Font *font, const uint8_t *glyph,
                     uint32_t foreground, uint32_t background);

// Draws a picture with its top-left pixel at (x, y), each of its pixels a square of scale x scale, its clear pixels
// left as they are; a picture not wholly on the screen, or at scale 0, is not drawn.
void screenDrawPicture(const struct Screen *screen, uint32_t x, uint32_t y, const struct Picture *picture,
                       uint32_t scale);
