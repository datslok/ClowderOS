// A screen in RAM for the console's tests: rows padded past the picture, everything first filled with a marker, so a
// test sees each pixel written and any write outside the picture.
#pragma once

#include "boot/boot.h"
#include "log/font.h"
#include "log/screen.h"

#include <stdint.h>

static constexpr uint32_t FAKE_SCREEN_PADDING = 3;
static constexpr uint32_t FAKE_SCREEN_MOST_PIXELS = 65536;
static constexpr uint32_t FAKE_SCREEN_UNTOUCHED = 0xA5A5A5A5;

struct FakeScreen {
    uint32_t pixels[FAKE_SCREEN_MOST_PIXELS];
    struct BootFramebuffer framebuffer;
    uint32_t stride;
};

enum FakeColours { FAKE_RED_HIGH, FAKE_BLUE_HIGH };

// A width x height framebuffer, red at bit 16 and blue at 0 (FAKE_RED_HIGH, the PC's usual order) or the other way.
struct BootFramebuffer *fakeScreen(struct FakeScreen *fake, uint32_t width, uint32_t height, enum FakeColours order);

// The pixel at framebuffer (not upright) position (x, y).
uint32_t fakePixel(const struct FakeScreen *fake, uint32_t x, uint32_t y);

// Whether every padding pixel still holds the marker.
bool fakePaddingUntouched(const struct FakeScreen *fake);

// How many pixels of the picture are not value.
uint32_t fakePixelsOtherThan(const struct FakeScreen *fake, uint32_t value);

// Whether upright pixels (x, y) on, through screen, show the glyph in the two colours.
bool fakeShowsGlyph(const struct Screen *screen, uint32_t x, uint32_t y, const struct Font *font, const uint8_t *glyph,
                    uint32_t foreground, uint32_t background);
