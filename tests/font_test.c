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

// The 8x16 font holds every printable ASCII character, each drawn: only the space is blank.
TEST(the8x16FontHoldsAscii) {
    CHECK_EQUAL(font8x16.width, 8);
    CHECK_EQUAL(font8x16.height, 16);
    for (uint32_t character = 0x20; character < 0x7f; character++) {
        CHECK(fontGlyphIndex(&font8x16, character) != font8x16.replacement);
        CHECK_EQUAL(blank(&font8x16, character), character == ' ');
    }
    CHECK_EQUAL(blank(&font8x16, 0xfffd), false);
}

// No two glyphs alike, so 'l', '1', 'I' and '|', or 'O' and '0', can be told apart.
TEST(the8x16FontsGlyphsAreAllDifferent) {
    for (uint32_t a = 0; a < font8x16.glyphCount; a++) {
        for (uint32_t b = a + 1; b < font8x16.glyphCount; b++) {
            const uint8_t *first = font8x16.bitmaps + a * glyphBytes(&font8x16);
            const uint8_t *second = font8x16.bitmaps + b * glyphBytes(&font8x16);
            CHECK(memcmp(first, second, glyphBytes(&font8x16)) != 0);
        }
    }
}
