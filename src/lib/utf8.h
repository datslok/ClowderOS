// UTF-8 decoding a byte at a time, as the WHATWG Encoding standard's decoder: every bad byte becomes one U+FFFD,
// so text from anywhere (programs, disks, the network) decodes to characters and never fails.
#pragma once

#include <stddef.h>
#include <stdint.h>

static constexpr uint32_t UTF8_REPLACEMENT = 0xFFFD;

// A decoder's state between bytes: zero-initialized ({}) to start.
struct Utf8Decoder {
    uint32_t character;
    uint8_t bytesNeeded;
    // The range the next continuation byte must fall in, which rules out overlong forms, surrogates and characters
    // past U+10FFFF at the second byte.
    uint8_t lowest;
    uint8_t highest;
};

// Feeds one byte; writes 0, 1 or 2 characters to characters and returns how many. Two when a byte breaks a sequence
// and starts a character of its own: U+FFFD, then it.
size_t utf8Decode(struct Utf8Decoder *decoder, uint8_t byte, uint32_t characters[static 2]);
