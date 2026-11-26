#include "lib/utf8.h"

static constexpr uint8_t CONTINUATION_LOWEST = 0x80;
static constexpr uint8_t CONTINUATION_HIGHEST = 0xBF;

// A byte with no sequence under way: a character, a sequence's start, or a byte that cannot start one.
static size_t start(struct Utf8Decoder *decoder, uint8_t byte, uint32_t *character) {
    decoder->lowest = CONTINUATION_LOWEST;
    decoder->highest = CONTINUATION_HIGHEST;
    if (byte <= 0x7F) {
        *character = byte;
        return 1;
    }
    if (byte >= 0xC2 && byte <= 0xDF) {
        decoder->bytesNeeded = 1;
        decoder->character = byte & 0x1F;
    } else if (byte >= 0xE0 && byte <= 0xEF) {
        // E0 80-9F would be overlong; ED A0-BF are the surrogates, U+D800-DFFF.
        decoder->lowest = byte == 0xE0 ? 0xA0 : CONTINUATION_LOWEST;
        decoder->highest = byte == 0xED ? 0x9F : CONTINUATION_HIGHEST;
        decoder->bytesNeeded = 2;
        decoder->character = byte & 0x0F;
    } else if (byte >= 0xF0 && byte <= 0xF4) {
        // F0 80-8F would be overlong; F4 90 and above pass U+10FFFF.
        decoder->lowest = byte == 0xF0 ? 0x90 : CONTINUATION_LOWEST;
        decoder->highest = byte == 0xF4 ? 0x8F : CONTINUATION_HIGHEST;
        decoder->bytesNeeded = 3;
        decoder->character = byte & 0x07;
    } else {
        *character = UTF8_REPLACEMENT;
        return 1;
    }
    return 0;
}

size_t utf8Decode(struct Utf8Decoder *decoder, uint8_t byte, uint32_t characters[static 2]) {
    if (decoder->bytesNeeded == 0) {
        return start(decoder, byte, &characters[0]);
    }
    if (byte < decoder->lowest || byte > decoder->highest) {
        decoder->bytesNeeded = 0;
        characters[0] = UTF8_REPLACEMENT;
        return 1 + start(decoder, byte, &characters[1]);
    }
    decoder->lowest = CONTINUATION_LOWEST;
    decoder->highest = CONTINUATION_HIGHEST;
    decoder->character = decoder->character << 6 | (byte & 0x3F);
    if (--decoder->bytesNeeded > 0) {
        return 0;
    }
    characters[0] = decoder->character;
    return 1;
}
