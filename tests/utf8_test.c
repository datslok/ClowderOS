#include "lib/utf8.h"
#include "test.h"

#include <string.h>

// Decodes text byte by byte into characters; returns how many.
static size_t decodeAll(struct Utf8Decoder *decoder, const char *text, size_t length, uint32_t *characters) {
    size_t count = 0;
    for (size_t index = 0; index < length; index++) {
        count += utf8Decode(decoder, (uint8_t)text[index], &characters[count]);
    }
    return count;
}

static size_t decodeText(const char *text, uint32_t *characters) {
    struct Utf8Decoder decoder = {};
    return decodeAll(&decoder, text, strlen(text), characters);
}

TEST(asciiIsItself) {
    uint32_t characters[8];
    REQUIRE_EQUAL(decodeText("Hi!", characters), 3u);
    CHECK_EQUAL(characters[0], (uint32_t)'H');
    CHECK_EQUAL(characters[2], (uint32_t)'!');
}

// One of each length: 'æ' (2 bytes), '€' (3), the cat's face U+1F431 (4).
TEST(multiByteCharactersAreDecoded) {
    uint32_t characters[8];
    REQUIRE_EQUAL(decodeText("\xC3\xA6\xE2\x82\xAC\xF0\x9F\x90\xB1", characters), 3u);
    CHECK_EQUAL(characters[0], 0xE6u);
    CHECK_EQUAL(characters[1], 0x20ACu);
    CHECK_EQUAL(characters[2], 0x1F431u);
}

// The bounds of each length: U+007F, U+0080, U+07FF, U+0800, U+FFFF, U+10000, U+10FFFF.
TEST(theEdgesOfEachLengthAreDecoded) {
    uint32_t characters[8];
    REQUIRE_EQUAL(
        decodeText("\x7F\xC2\x80\xDF\xBF\xE0\xA0\x80\xEF\xBF\xBF\xF0\x90\x80\x80\xF4\x8F\xBF\xBF", characters), 7u);
    const uint32_t expected[] = {0x7F, 0x80, 0x7FF, 0x800, 0xFFFF, 0x10000, 0x10FFFF};
    for (size_t index = 0; index < 7; index++) {
        CHECK_EQUAL(characters[index], expected[index]);
    }
}

// A character split across writes, as a console is given text in pieces.
TEST(aCharacterSplitAcrossCallsIsDecoded) {
    struct Utf8Decoder decoder = {};
    uint32_t characters[4];
    CHECK_EQUAL(decodeAll(&decoder, "\xE2\x82", 2, characters), 0u);
    REQUIRE_EQUAL(decodeAll(&decoder, "\xAC", 1, characters), 1u);
    CHECK_EQUAL(characters[0], 0x20ACu);
}

// Each bad byte is one U+FFFD, as the WHATWG Encoding standard's decoder: stray continuations, bytes never used
// (C0, C1, F5-FF), overlong forms (E0 80, F0 80), surrogates (ED A0), past U+10FFFF (F4 90).
TEST(eachBadByteIsOneReplacement) {
    const char *bad[] = {"\x80", "\xBF",         "\xC0\x80",     "\xC1\xBF",         "\xF5",
                         "\xFF", "\xE0\x80\x80", "\xED\xA0\x80", "\xF0\x80\x80\x80", "\xF4\x90\x80\x80"};
    const size_t replacements[] = {1, 1, 2, 2, 1, 1, 3, 3, 4, 4};
    for (size_t index = 0; index < sizeof replacements / sizeof replacements[0]; index++) {
        uint32_t characters[8];
        size_t count = decodeText(bad[index], characters);
        CHECK_EQUAL(count, replacements[index]);
        for (size_t character = 0; character < count; character++) {
            CHECK_EQUAL(characters[character], UTF8_REPLACEMENT);
        }
    }
}

// A sequence cut short by another start: one U+FFFD, then the byte that broke it is read afresh.
TEST(aSequenceCutShortKeepsTheNextCharacter) {
    uint32_t characters[8];
    REQUIRE_EQUAL(decodeText("\xE2\x82\x41", characters), 2u);
    CHECK_EQUAL(characters[0], UTF8_REPLACEMENT);
    CHECK_EQUAL(characters[1], (uint32_t)'A');
    REQUIRE_EQUAL(decodeText("\xC3\xC3\xA6", characters), 2u);
    CHECK_EQUAL(characters[0], UTF8_REPLACEMENT);
    CHECK_EQUAL(characters[1], 0xE6u);
}
