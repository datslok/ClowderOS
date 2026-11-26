#include "log/font.h"

#include <stddef.h>

// A binary search over the ranges: a few hundred at most, so about 9 steps for any character.
uint32_t fontGlyphIndex(const struct Font *font, uint32_t character) {
    size_t low = 0;
    size_t high = font->rangeCount;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        const struct FontRange *range = &font->ranges[middle];
        if (character < range->first) {
            high = middle;
        } else if (character - range->first >= range->count) {
            low = middle + 1;
        } else {
            return range->glyph + (character - range->first);
        }
    }
    return font->replacement;
}

const uint8_t *fontGlyph(const struct Font *font, uint32_t character) {
    size_t glyphBytes = (size_t)font->height * font->bytesPerRow;
    return font->bitmaps + fontGlyphIndex(font, character) * glyphBytes;
}
