// The console's bitmap fonts: our own, drawn as text in src/log/fonts/ and turned into C by tools/font_build.py
// (docs/architecture/console.md).
#pragma once

#include "settings/settings.h"

#include <stdint.h>

// A run of consecutive characters, first to first + count - 1, whose glyphs start at glyph; sorted by first.
struct FontRange {
    uint32_t first;
    uint32_t count;
    uint32_t glyph;
};

// Each glyph is height rows of bytesPerRow bytes, the leftmost pixel in the top bit; glyph i starts at
// bitmaps + i * height * bytesPerRow. Glyphs are found by character through the ranges, as FreeBSD's vt fonts.
struct Font {
    uint8_t width;
    uint8_t height;
    uint8_t bytesPerRow;
    uint32_t glyphCount;
    uint32_t rangeCount;
    // The glyph drawn for a character the font lacks: U+FFFD's.
    uint32_t replacement;
    const struct FontRange *ranges;
    const uint8_t *bitmaps;
};

// The kernel's fonts, from src/log/fonts/: 8x16, and 16x32 for big screens.
extern const struct Font font8x16;
extern const struct Font font16x32;

// console.font=: auto (the default), 8x16 or 16x32.
extern const struct SettingsTable fontSettings;

// The font console.font= chose, else the one for a screen of this many pixels, by Linux's rule (lib/fonts/fonts.c,
// get_default_font): each font's preference, less one for every thousand cells past 20,000 it would give, so big
// screens get the bigger font.
const struct Font *fontForScreen(uint64_t width, uint64_t height);

// The glyph's index for a character; the replacement's when the font lacks it.
uint32_t fontGlyphIndex(const struct Font *font, uint32_t character);

// The glyph's first row for a character.
const uint8_t *fontGlyph(const struct Font *font, uint32_t character);
