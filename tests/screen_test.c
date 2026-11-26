#include "log/picture.h"
#include "log/screen.h"
#include "screen_helpers.h"
#include "test.h"

static struct FakeScreen fake;

// Each channel cut to its size, at its shift: the PC's usual order, the other, and 5-6-5 bits.
TEST(coloursArePlacedByTheScreensMasks) {
    struct Screen screen;
    screenInit(&screen, fakeScreen(&fake, 4, 4, FAKE_RED_HIGH));
    CHECK_EQUAL(screenColour(&screen, 0x12, 0x34, 0x56), 0x123456u);
    screenInit(&screen, fakeScreen(&fake, 4, 4, FAKE_BLUE_HIGH));
    CHECK_EQUAL(screenColour(&screen, 0x12, 0x34, 0x56), 0x563412u);
    struct BootFramebuffer *framebuffer = fakeScreen(&fake, 4, 4, FAKE_RED_HIGH);
    framebuffer->redSize = 5;
    framebuffer->redShift = 11;
    framebuffer->greenSize = 6;
    framebuffer->greenShift = 5;
    framebuffer->blueSize = 5;
    framebuffer->blueShift = 0;
    screenInit(&screen, framebuffer);
    CHECK_EQUAL(screenColour(&screen, 0xFF, 0xFF, 0xFF), 0xFFFFu);
    CHECK_EQUAL(screenColour(&screen, 0x80, 0x40, 0x08), (0x10u << 11) | (0x10u << 5) | 0x01u);
}

// Every pixel of the cell is foreground or background; nothing outside it is written.
TEST(aGlyphIsDrawnInItsCell) {
    struct Screen screen;
    screenInit(&screen, fakeScreen(&fake, 20, 20, FAKE_RED_HIGH));
    const uint8_t *glyph = fontGlyph(&font8x16, 'A');
    screenDrawGlyph(&screen, 3, 2, &font8x16, glyph, 0xFFFFFF, 0x000011);
    CHECK(fakeShowsGlyph(&screen, 3, 2, &font8x16, glyph, 0xFFFFFF, 0x000011));
    CHECK_EQUAL(fakePixelsOtherThan(&fake, FAKE_SCREEN_UNTOUCHED), 8u * 16u);
    CHECK(fakePaddingUntouched(&fake));
}

// A glyph that does not wholly fit is not drawn at all, at any edge.
TEST(aGlyphPastTheEdgeIsNotDrawn) {
    struct Screen screen;
    screenInit(&screen, fakeScreen(&fake, 20, 20, FAKE_RED_HIGH));
    const uint8_t *glyph = fontGlyph(&font8x16, 'A');
    screenDrawGlyph(&screen, 13, 0, &font8x16, glyph, 1, 2);
    screenDrawGlyph(&screen, 0, 5, &font8x16, glyph, 1, 2);
    screenDrawGlyph(&screen, 20, 0, &font8x16, glyph, 1, 2);
    screenDrawGlyph(&screen, UINT32_MAX, UINT32_MAX, &font8x16, glyph, 1, 2);
    CHECK_EQUAL(fakePixelsOtherThan(&fake, FAKE_SCREEN_UNTOUCHED), 0u);
    screenDrawGlyph(&screen, 12, 4, &font8x16, glyph, 1, 2);
    CHECK_EQUAL(fakePixelsOtherThan(&fake, FAKE_SCREEN_UNTOUCHED), 8u * 16u);
}

TEST(aFillIsCutToTheScreen) {
    struct Screen screen;
    screenInit(&screen, fakeScreen(&fake, 10, 6, FAKE_RED_HIGH));
    screenFill(&screen, 8, 4, 100, 100, 7);
    CHECK_EQUAL(fakePixelsOtherThan(&fake, FAKE_SCREEN_UNTOUCHED), 4u);
    screenFill(&screen, 0, 0, UINT32_MAX, UINT32_MAX, 7);
    CHECK_EQUAL(fakePixelsOtherThan(&fake, 7), 0u);
    CHECK(fakePaddingUntouched(&fake));
    screenFill(&screen, 10, 0, 1, 1, 9);
    screenFill(&screen, 0, 6, 1, 1, 9);
    CHECK_EQUAL(fakePixelsOtherThan(&fake, 7), 0u);
}

// Limine's mapping for each turn (PROTOCOL.md, upright_rotation), on a 6x4 framebuffer: upright pixel (1, 0) is
// framebuffer pixel (1, 0) unturned, (W - 1 - y, x) = (5, 1) at 90, (W - 1 - x, H - 1 - y) = (4, 3) at 180, and
// (y, H - 1 - x) = (0, 2) at 270.
TEST(eachRotationMapsTheUprightPicture) {
    const enum BootRotation turns[] = {BOOT_ROTATION_0, BOOT_ROTATION_90, BOOT_ROTATION_180, BOOT_ROTATION_270};
    const uint32_t expectedX[] = {1, 5, 4, 0};
    const uint32_t expectedY[] = {0, 1, 3, 2};
    const uint32_t uprightWidth[] = {6, 4, 6, 4};
    for (size_t index = 0; index < 4; index++) {
        struct BootFramebuffer *framebuffer = fakeScreen(&fake, 6, 4, FAKE_RED_HIGH);
        framebuffer->rotation = turns[index];
        struct Screen screen;
        screenInit(&screen, framebuffer);
        CHECK_EQUAL(screen.width, uprightWidth[index]);
        CHECK_EQUAL(screen.height, 24 / uprightWidth[index]);
        screenFill(&screen, 1, 0, 1, 1, 7);
        CHECK_EQUAL(fakePixel(&fake, expectedX[index], expectedY[index]), 7u);
        CHECK_EQUAL(fakePixelsOtherThan(&fake, FAKE_SCREEN_UNTOUCHED), 1u);
        // The whole upright picture covers the framebuffer exactly.
        screenFill(&screen, 0, 0, screen.width, screen.height, 7);
        CHECK_EQUAL(fakePixelsOtherThan(&fake, 7), 0u);
        CHECK(fakePaddingUntouched(&fake));
    }
}

// A glyph on a panel turned 90 degrees: each upright pixel lands where Limine's formula puts it.
TEST(aGlyphIsDrawnUprightOnATurnedPanel) {
    struct BootFramebuffer *framebuffer = fakeScreen(&fake, 16, 8, FAKE_RED_HIGH);
    framebuffer->rotation = BOOT_ROTATION_90;
    struct Screen screen;
    screenInit(&screen, framebuffer);
    const uint8_t *glyph = fontGlyph(&font8x16, 'R');
    screenDrawGlyph(&screen, 0, 0, &font8x16, glyph, 1, 2);
    for (uint32_t y = 0; y < 16; y++) {
        for (uint32_t x = 0; x < 8; x++) {
            bool lit = glyph[y] & (0x80 >> x);
            CHECK_EQUAL(fakePixel(&fake, 16 - 1 - y, x), lit ? 1u : 2u);
        }
    }
}

static const struct PictureColour TWO_COLOURS[] = {{0x12, 0x34, 0x56}, {0xff, 0x00, 0x80}};
// 3x2, with clear pixels (0) between the two colours.
static const uint8_t SMALL_PIXELS[] = {1, 0, 2, 0, 2, 1};
static const struct Picture SMALL = {
    .width = 3, .height = 2, .colourCount = 2, .colours = TWO_COLOURS, .pixels = SMALL_PIXELS};

// Each picture pixel a square of scale x scale screen pixels in the screen's colours; clear pixels left as they were.
TEST(aPictureIsDrawnScaledLeavingItsClearPixels) {
    struct Screen screen;
    screenInit(&screen, fakeScreen(&fake, 20, 20, FAKE_BLUE_HIGH));
    screenDrawPicture(&screen, 2, 3, &SMALL, 2);
    for (uint32_t y = 0; y < 4; y++) {
        for (uint32_t x = 0; x < 6; x++) {
            uint8_t index = SMALL_PIXELS[y / 2 * 3 + x / 2];
            const struct PictureColour *colour = &TWO_COLOURS[index - 1];
            uint32_t wanted =
                index == 0 ? FAKE_SCREEN_UNTOUCHED : screenColour(&screen, colour->red, colour->green, colour->blue);
            CHECK_EQUAL(fakePixel(&fake, 2 + x, 3 + y), wanted);
        }
    }
    CHECK_EQUAL(fakePixelsOtherThan(&fake, FAKE_SCREEN_UNTOUCHED), 4u * 2u * 2u);
    CHECK(fakePaddingUntouched(&fake));
}

// As a glyph: a picture not wholly on the screen is not drawn, nor one at scale 0.
TEST(aPicturePastTheEdgeIsNotDrawn) {
    struct Screen screen;
    screenInit(&screen, fakeScreen(&fake, 20, 20, FAKE_RED_HIGH));
    screenDrawPicture(&screen, 15, 0, &SMALL, 2);
    screenDrawPicture(&screen, 0, 17, &SMALL, 2);
    screenDrawPicture(&screen, 0, 0, &SMALL, 0);
    screenDrawPicture(&screen, 0, 0, &SMALL, UINT32_MAX);
    screenDrawPicture(&screen, UINT32_MAX, UINT32_MAX, &SMALL, 1);
    CHECK_EQUAL(fakePixelsOtherThan(&fake, FAKE_SCREEN_UNTOUCHED), 0u);
    screenDrawPicture(&screen, 14, 16, &SMALL, 2);
    CHECK_EQUAL(fakePixelsOtherThan(&fake, FAKE_SCREEN_UNTOUCHED), 16u);
}
