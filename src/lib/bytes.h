// Little-endian numbers read from and written to bytes at any alignment, as firmware tables and files lay them out:
// copied, never read in place, so an unaligned field is no fault and no undefined behaviour. x86-64 is little-endian,
// so a copy is the read.
#pragma once

#include "lib/memory.h"

#include <stdint.h>

static inline uint16_t load16(const uint8_t *bytes) {
    uint16_t value;
    memcpy(&value, bytes, sizeof value);
    return value;
}

static inline uint32_t load32(const uint8_t *bytes) {
    uint32_t value;
    memcpy(&value, bytes, sizeof value);
    return value;
}

static inline uint64_t load64(const uint8_t *bytes) {
    uint64_t value;
    memcpy(&value, bytes, sizeof value);
    return value;
}

static inline void store16(uint8_t *bytes, uint16_t value) {
    memcpy(bytes, &value, sizeof value);
}

static inline void store32(uint8_t *bytes, uint32_t value) {
    memcpy(bytes, &value, sizeof value);
}

static inline void store64(uint8_t *bytes, uint64_t value) {
    memcpy(bytes, &value, sizeof value);
}
