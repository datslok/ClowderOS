#include "log/screen.h"

static constexpr ptrdiff_t BYTES_PER_PIXEL = 4;

// A size past 32 bits is cut, which only draws on less of it: bootCheck bounds the framebuffer's bytes, not its
// width.
static uint32_t cut(uint64_t size) {
    return size > UINT32_MAX ? UINT32_MAX : (uint32_t)size;
}

// The upright picture's corner and steps for each turn, from Limine's mapping (PROTOCOL.md, upright_rotation): turned
// 90 degrees, upright pixel (x, y) is framebuffer pixel (width - 1 - y, x).
void screenInit(struct Screen *screen, const struct BootFramebuffer *framebuffer) {
    uint8_t *base = framebuffer->address;
    ptrdiff_t pitch = (ptrdiff_t)framebuffer->pitch;
    ptrdiff_t lastColumn = ((ptrdiff_t)framebuffer->width - 1) * BYTES_PER_PIXEL;
    ptrdiff_t lastRow = ((ptrdiff_t)framebuffer->height - 1) * pitch;
    *screen = (struct Screen){
        .origin = base,
        .stepX = BYTES_PER_PIXEL,
        .stepY = pitch,
        .width = cut(framebuffer->width),
        .height = cut(framebuffer->height),
        .redSize = framebuffer->redSize,
        .redShift = framebuffer->redShift,
        .greenSize = framebuffer->greenSize,
        .greenShift = framebuffer->greenShift,
        .blueSize = framebuffer->blueSize,
        .blueShift = framebuffer->blueShift,
    };
    switch (framebuffer->rotation) {
    case BOOT_ROTATION_0:
        break;
    case BOOT_ROTATION_90:
        screen->origin = base + lastColumn;
        screen->stepX = pitch;
        screen->stepY = -BYTES_PER_PIXEL;
        break;
    case BOOT_ROTATION_180:
        screen->origin = base + lastRow + lastColumn;
        screen->stepX = -BYTES_PER_PIXEL;
        screen->stepY = -pitch;
        break;
    case BOOT_ROTATION_270:
        screen->origin = base + lastRow;
        screen->stepX = -pitch;
        screen->stepY = BYTES_PER_PIXEL;
        break;
    }
    if (framebuffer->rotation == BOOT_ROTATION_90 || framebuffer->rotation == BOOT_ROTATION_270) {
        screen->width = cut(framebuffer->height);
        screen->height = cut(framebuffer->width);
    }
}

static uint32_t channel(uint8_t value, uint8_t size, uint8_t shift) {
    return (uint32_t)(value >> (8 - size)) << shift;
}

uint32_t screenColour(const struct Screen *screen, uint8_t red, uint8_t green, uint8_t blue) {
    return channel(red, screen->redSize, screen->redShift) | channel(green, screen->greenSize, screen->greenShift) |
           channel(blue, screen->blueSize, screen->blueShift);
}

static uint8_t *pixelAt(const struct Screen *screen, uint32_t x, uint32_t y) {
    return screen->origin + (ptrdiff_t)x * screen->stepX + (ptrdiff_t)y * screen->stepY;
}

static void put(uint8_t *pixel, uint32_t value) {
    *(uint32_t *)pixel = value;
}

void screenFill(const struct Screen *screen, uint32_t x, uint32_t y, uint32_t width, uint32_t height, uint32_t pixel) {
    if (x >= screen->width || y >= screen->height) {
        return;
    }
    width = width < screen->width - x ? width : screen->width - x;
    height = height < screen->height - y ? height : screen->height - y;
    uint8_t *row = pixelAt(screen, x, y);
    for (uint32_t line = 0; line < height; line++, row += screen->stepY) {
        uint8_t *at = row;
        for (uint32_t column = 0; column < width; column++, at += screen->stepX) {
            put(at, pixel);
        }
    }
}

// Each pixel written once, foreground or background, so the cell needs no clearing first. A pixel at a time; Linux
// packs pre-coloured pairs into words (docs/research/CONSOLE.md), worth it only if measuring says so.
void screenDrawGlyph(const struct Screen *screen, uint32_t x, uint32_t y, const struct Font *font, const uint8_t *glyph,
                     uint32_t foreground, uint32_t background) {
    if (x >= screen->width || font->width > screen->width - x || y >= screen->height ||
        font->height > screen->height - y) {
        return;
    }
    uint8_t *row = pixelAt(screen, x, y);
    for (uint32_t line = 0; line < font->height; line++, row += screen->stepY, glyph += font->bytesPerRow) {
        uint8_t *at = row;
        for (uint32_t column = 0; column < font->width; column++, at += screen->stepX) {
            bool lit = glyph[column / 8] & (0x80 >> (column % 8));
            put(at, lit ? foreground : background);
        }
    }
}

static bool fits(uint32_t start, uint64_t size, uint32_t limit) {
    return start < limit && size <= limit - start;
}

// The colours converted once, then each pixel's square filled. A scaled pixel at a time: the panic screen draws one
// picture, once.
void screenDrawPicture(const struct Screen *screen, uint32_t x, uint32_t y, const struct Picture *picture,
                       uint32_t scale) {
    if (!fits(x, (uint64_t)picture->width * scale, screen->width) ||
        !fits(y, (uint64_t)picture->height * scale, screen->height)) {
        return;
    }
    uint32_t colours[PICTURE_COLOURS_MAX + 1] = {};
    uint8_t colourCount = picture->colourCount < PICTURE_COLOURS_MAX ? picture->colourCount : PICTURE_COLOURS_MAX;
    for (uint8_t index = 0; index < colourCount; index++) {
        const struct PictureColour *colour = &picture->colours[index];
        colours[index + 1] = screenColour(screen, colour->red, colour->green, colour->blue);
    }
    for (uint32_t row = 0; row < picture->height; row++) {
        for (uint32_t column = 0; column < picture->width; column++) {
            uint8_t pixel = picture->pixels[row * picture->width + column];
            if (pixel != 0 && pixel <= colourCount) {
                screenFill(screen, x + column * scale, y + row * scale, scale, scale, colours[pixel]);
            }
        }
    }
}

void screenMove(struct Screen *screen, ptrdiff_t offset) {
    screen->origin += offset;
}
