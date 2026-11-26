#include "screen_helpers.h"

#include <stdlib.h>

struct BootFramebuffer *fakeScreen(struct FakeScreen *fake, uint32_t width, uint32_t height, enum FakeColours order) {
    fake->stride = width + FAKE_SCREEN_PADDING;
    if ((uint64_t)fake->stride * height > FAKE_SCREEN_MOST_PIXELS) {
        abort();
    }
    for (uint32_t index = 0; index < FAKE_SCREEN_MOST_PIXELS; index++) {
        fake->pixels[index] = FAKE_SCREEN_UNTOUCHED;
    }
    fake->framebuffer = (struct BootFramebuffer){
        .address = fake->pixels,
        .width = width,
        .height = height,
        .pitch = fake->stride * 4,
        .bitsPerPixel = 32,
        .pixels = BOOT_PIXELS_RGB,
        .redSize = 8,
        .redShift = order == FAKE_RED_HIGH ? 16 : 0,
        .greenSize = 8,
        .greenShift = 8,
        .blueSize = 8,
        .blueShift = order == FAKE_RED_HIGH ? 0 : 16,
    };
    return &fake->framebuffer;
}

uint32_t fakePixel(const struct FakeScreen *fake, uint32_t x, uint32_t y) {
    return fake->pixels[y * fake->stride + x];
}

bool fakePaddingUntouched(const struct FakeScreen *fake) {
    for (uint32_t y = 0; y < fake->framebuffer.height; y++) {
        for (uint32_t x = (uint32_t)fake->framebuffer.width; x < fake->stride; x++) {
            if (fakePixel(fake, x, y) != FAKE_SCREEN_UNTOUCHED) {
                return false;
            }
        }
    }
    return true;
}

uint32_t fakePixelsOtherThan(const struct FakeScreen *fake, uint32_t value) {
    uint32_t count = 0;
    for (uint32_t y = 0; y < fake->framebuffer.height; y++) {
        for (uint32_t x = 0; x < fake->framebuffer.width; x++) {
            count += fakePixel(fake, x, y) != value;
        }
    }
    return count;
}

// Reads through the screen's own corner and steps: the rotation tests check those separately, by Limine's formula.
static uint32_t uprightPixel(const struct Screen *screen, uint32_t x, uint32_t y) {
    return *(const uint32_t *)(screen->origin + (ptrdiff_t)x * screen->stepX + (ptrdiff_t)y * screen->stepY);
}

bool fakeShowsGlyph(const struct Screen *screen, uint32_t x, uint32_t y, const struct Font *font, const uint8_t *glyph,
                    uint32_t foreground, uint32_t background) {
    for (uint32_t row = 0; row < font->height; row++) {
        for (uint32_t column = 0; column < font->width; column++) {
            bool lit = glyph[row * font->bytesPerRow + column / 8] & (0x80 >> (column % 8));
            if (uprightPixel(screen, x + column, y + row) != (lit ? foreground : background)) {
                return false;
            }
        }
    }
    return true;
}
