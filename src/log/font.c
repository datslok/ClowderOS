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

// Linux's preferences: its VGA 8x16 0, Terminus 16x32 -1, so a tie keeps the smaller font.
static const struct {
    const struct Font *font;
    int preference;
} KERNEL_FONTS[] = {
    {.font = &font8x16, .preference = 0},
    {.font = &font16x32, .preference = -1},
};

// Our own name, as Linux's fbcon=font: names Linux's fonts; after "auto", in KERNEL_FONTS' order.
static const char *const FONT_CHOICES[] = {"auto", "8x16", "16x32"};
static int chosenFont;
static const struct Setting FONT_SETTINGS[] = {
    {.name = "console.font",
     .type = SETTING_CHOICE,
     .variable = &chosenFont,
     .choices = FONT_CHOICES,
     .choiceCount = 3},
};
const struct SettingsTable fontSettings = SETTINGS_TABLE(FONT_SETTINGS);

// Linux's score also adds 1000 when a screen under 400 rows gets a font of at most 8 rows, the same for both of ours.
static constexpr uint64_t MOST_THOUSANDS_OF_CELLS = 20;

const struct Font *fontForScreen(uint64_t width, uint64_t height) {
    if (chosenFont > 0) {
        return KERNEL_FONTS[chosenFont - 1].font;
    }
    const struct Font *best = KERNEL_FONTS[0].font;
    int64_t bestScore = INT64_MIN;
    for (size_t index = 0; index < sizeof KERNEL_FONTS / sizeof KERNEL_FONTS[0]; index++) {
        const struct Font *font = KERNEL_FONTS[index].font;
        uint64_t thousands = (width / font->width) * (height / font->height) / 1000;
        int64_t score = KERNEL_FONTS[index].preference;
        if (thousands > MOST_THOUSANDS_OF_CELLS) {
            score -= (int64_t)(thousands - MOST_THOUSANDS_OF_CELLS);
        }
        if (score > bestScore) {
            best = font;
            bestScore = score;
        }
    }
    return best;
}

const uint8_t *fontGlyph(const struct Font *font, uint32_t character) {
    size_t glyphBytes = (size_t)font->height * font->bytesPerRow;
    return font->bitmaps + fontGlyphIndex(font, character) * glyphBytes;
}
