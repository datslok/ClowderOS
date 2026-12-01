#include "lib/pattern.h"

#include "lib/memory.h"

// The pattern's 8-byte word at an 8-aligned address, so a word and its bytes agree wherever a block starts.
static uint64_t patternWord(uint64_t alignedAddress, uint64_t key) {
    return alignedAddress ^ key;
}

static uint8_t patternByte(uint64_t address, uint64_t key) {
    return (uint8_t)(patternWord(address & ~7ull, key) >> (8 * (address & 7)));
}

// Whole words when address and size allow, as pages and big blocks always do: byte by byte, a 100,000-step run
// takes seconds instead of a fraction of one.
static bool wordsFit(uint64_t address, size_t size) {
    return address % 8 == 0 && size % 8 == 0;
}

void patternFill(void *bytes, size_t size, uint64_t address, uint64_t key) {
    if (wordsFit(address, size)) {
        for (size_t offset = 0; offset < size; offset += 8) {
            uint64_t word = patternWord(address + offset, key);
            memcpy((uint8_t *)bytes + offset, &word, 8);
        }
        return;
    }
    for (size_t offset = 0; offset < size; offset++) {
        ((uint8_t *)bytes)[offset] = patternByte(address + offset, key);
    }
}

size_t patternCheck(const void *bytes, size_t size, uint64_t address, uint64_t key) {
    size_t start = 0;
    if (wordsFit(address, size)) {
        while (start < size) {
            uint64_t word = 0;
            memcpy(&word, (const uint8_t *)bytes + start, 8);
            if (word != patternWord(address + start, key)) {
                break;
            }
            start += 8;
        }
    }
    for (size_t offset = start; offset < size; offset++) {
        if (((const uint8_t *)bytes)[offset] != patternByte(address + offset, key)) {
            return offset;
        }
    }
    return PATTERN_INTACT;
}

size_t patternCheckZero(const void *bytes, size_t size) {
    size_t start = 0;
    while (start + 8 <= size) {
        uint64_t word = 0;
        memcpy(&word, (const uint8_t *)bytes + start, 8);
        if (word != 0) {
            break;
        }
        start += 8;
    }
    for (size_t offset = start; offset < size; offset++) {
        if (((const uint8_t *)bytes)[offset] != 0) {
            return offset;
        }
    }
    return PATTERN_INTACT;
}
