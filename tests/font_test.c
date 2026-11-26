#include "log/font.h"
#include "test.h"

#include <string.h>

// A small font by hand: 'A'-'C' and 'x' in two ranges, then U+FFFD; 2x2 pixels, glyph i's bytes all i + 1.
static const struct FontRange smallRanges[] = {
    {.first = 'A', .count = 3, .glyph = 0},
    {.first = 'x', .count = 1, .glyph = 3},
    {.first = 0xfffd, .count = 1, .glyph = 4},
};
static const uint8_t smallBitmaps[] = {1, 1, 2, 2, 3, 3, 4, 4, 5, 5};
static const struct Font smallFont = {
    .width = 2,
    .height = 2,
    .bytesPerRow = 1,
    .glyphCount = 5,
    .rangeCount = 3,
    .replacement = 4,
    .ranges = smallRanges,
    .bitmaps = smallBitmaps,
};

TEST(aCharacterInARangeFindsItsGlyph) {
    CHECK_EQUAL(fontGlyphIndex(&smallFont, 'A'), 0u);
    CHECK_EQUAL(fontGlyphIndex(&smallFont, 'C'), 2u);
    CHECK_EQUAL(fontGlyphIndex(&smallFont, 'x'), 3u);
    CHECK_EQUAL(fontGlyphIndex(&smallFont, 0xfffd), 4u);
    CHECK_EQUAL(fontGlyph(&smallFont, 'B')[0], 2);
    CHECK_EQUAL(fontGlyph(&smallFont, 'x')[1], 4);
}

// Below the first range, between ranges, past the last and past Unicode: the replacement, never out of the bitmaps.
TEST(aCharacterTheFontLacksGetsTheReplacement) {
    CHECK_EQUAL(fontGlyphIndex(&smallFont, 0), 4u);
    CHECK_EQUAL(fontGlyphIndex(&smallFont, '@'), 4u);
    CHECK_EQUAL(fontGlyphIndex(&smallFont, 'D'), 4u);
    CHECK_EQUAL(fontGlyphIndex(&smallFont, 'w'), 4u);
    CHECK_EQUAL(fontGlyphIndex(&smallFont, 'y'), 4u);
    CHECK_EQUAL(fontGlyphIndex(&smallFont, 0x10ffff), 4u);
    CHECK_EQUAL(fontGlyphIndex(&smallFont, 0xffffffff), 4u);
    CHECK_EQUAL(fontGlyph(&smallFont, 'D')[0], 5);
}

static size_t glyphBytes(const struct Font *font) {
    return (size_t)font->height * font->bytesPerRow;
}

static bool blank(const struct Font *font, uint32_t character) {
    const uint8_t *glyph = fontGlyph(font, character);
    for (size_t i = 0; i < glyphBytes(font); i++) {
        if (glyph[i] != 0) {
            return false;
        }
    }
    return true;
}

static const struct Font *const FONTS[] = {&font8x16, &font16x32};

// Each font holds every printable ASCII character, each drawn: only the space is blank.
TEST(eachFontHoldsAscii) {
    CHECK_EQUAL(font8x16.width, 8);
    CHECK_EQUAL(font8x16.height, 16);
    CHECK_EQUAL(font16x32.width, 16);
    CHECK_EQUAL(font16x32.height, 32);
    for (size_t index = 0; index < 2; index++) {
        const struct Font *font = FONTS[index];
        for (uint32_t character = 0x20; character < 0x7f; character++) {
            CHECK(fontGlyphIndex(font, character) != font->replacement);
            CHECK_EQUAL(blank(font, character), character == ' ');
        }
        CHECK_EQUAL(blank(font, 0xfffd), false);
    }
}

// Latin-1 (Norwegian's æ, ø, å among it), box drawing and block elements, in both fonts; the no-break space and the
// soft hyphen share the space's and the hyphen's glyphs.
TEST(eachFontHoldsLatin1BoxDrawingAndBlocks) {
    for (size_t index = 0; index < 2; index++) {
        const struct Font *font = FONTS[index];
        for (uint32_t character = 0xa1; character <= 0xff; character++) {
            CHECK(fontGlyphIndex(font, character) != font->replacement);
        }
        for (uint32_t character = 0x2500; character <= 0x259f; character++) {
            CHECK(fontGlyphIndex(font, character) != font->replacement);
        }
        CHECK_EQUAL(fontGlyphIndex(font, 0xa0), fontGlyphIndex(font, ' '));
        CHECK_EQUAL(fontGlyphIndex(font, 0xad), fontGlyphIndex(font, '-'));
    }
}

// No two glyphs alike, so 'l', '1', 'I' and '|', or 'O', '0' and O with a stroke, can be told apart.
TEST(eachFontsGlyphsAreAllDifferent) {
    for (size_t index = 0; index < 2; index++) {
        const struct Font *font = FONTS[index];
        for (uint32_t a = 0; a < font->glyphCount; a++) {
            for (uint32_t b = a + 1; b < font->glyphCount; b++) {
                const uint8_t *first = font->bitmaps + a * glyphBytes(font);
                const uint8_t *second = font->bitmaps + b * glyphBytes(font);
                CHECK(memcmp(first, second, glyphBytes(font)) != 0);
            }
        }
    }
}

// Linux's rule (lib/fonts/fonts.c, get_default_font): a bigger font once the smaller would give more than 20,000
// cells. QEMU's 1280x800 and 1920x1080 keep 8x16; 2560x1440, 3440x1440 and 8K take 16x32, as Limine's own terminal
// doubles its font from 2560x1440.
TEST(theFontIsPickedByTheScreensSize) {
    CHECK_EQUAL(fontForScreen(1280, 800), &font8x16);
    CHECK_EQUAL(fontForScreen(1920, 1080), &font8x16);
    CHECK_EQUAL(fontForScreen(2560, 1440), &font16x32);
    CHECK_EQUAL(fontForScreen(3440, 1440), &font16x32);
    CHECK_EQUAL(fontForScreen(7680, 4320), &font16x32);
    CHECK_EQUAL(fontForScreen(640, 480), &font8x16);
    CHECK_EQUAL(fontForScreen(320, 200), &font8x16);
    CHECK_EQUAL(fontForScreen(0, 0), &font8x16);
}
