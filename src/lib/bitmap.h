// Bitmaps of 64-bit words, one bit an item (a core, as Linux's cpumask). Setting and clearing are atomic, so cores
// may change their own bits while another reads the map; reads are relaxed loads.
#pragma once

#include <stddef.h>
#include <stdint.h>

static constexpr size_t BITMAP_WORD_BITS = 64;

// The words a map of bits items needs.
static inline size_t bitmapWords(size_t bits) {
    return (bits + BITMAP_WORD_BITS - 1) / BITMAP_WORD_BITS;
}

static inline void bitmapSet(uint64_t *map, size_t bit) {
    __atomic_fetch_or(&map[bit / BITMAP_WORD_BITS], 1ull << bit % BITMAP_WORD_BITS, __ATOMIC_RELEASE);
}

static inline void bitmapClear(uint64_t *map, size_t bit) {
    __atomic_fetch_and(&map[bit / BITMAP_WORD_BITS], ~(1ull << bit % BITMAP_WORD_BITS), __ATOMIC_RELEASE);
}

static inline bool bitmapTest(const uint64_t *map, size_t bit) {
    return (__atomic_load_n(&map[bit / BITMAP_WORD_BITS], __ATOMIC_ACQUIRE) >> bit % BITMAP_WORD_BITS & 1) != 0;
}

// The first set bit from bit on, or bits when there is none.
static inline size_t bitmapNext(const uint64_t *map, size_t bits, size_t bit) {
    while (bit < bits) {
        uint64_t word = __atomic_load_n(&map[bit / BITMAP_WORD_BITS], __ATOMIC_ACQUIRE) >> bit % BITMAP_WORD_BITS;
        if (word != 0) {
            bit += (size_t)__builtin_ctzll(word);
            return bit < bits ? bit : bits;
        }
        bit = (bit / BITMAP_WORD_BITS + 1) * BITMAP_WORD_BITS;
    }
    return bits;
}

// The set bits among the first bits.
static inline size_t bitmapCount(const uint64_t *map, size_t bits) {
    size_t count = 0;
    for (size_t word = 0; word < bits / BITMAP_WORD_BITS; word++) {
        count += (size_t)__builtin_popcountll(__atomic_load_n(&map[word], __ATOMIC_ACQUIRE));
    }
    if (bits % BITMAP_WORD_BITS != 0) {
        uint64_t last = __atomic_load_n(&map[bits / BITMAP_WORD_BITS], __ATOMIC_ACQUIRE);
        count += (size_t)__builtin_popcountll(last & ((1ull << bits % BITMAP_WORD_BITS) - 1));
    }
    return count;
}

static inline bool bitmapEmpty(const uint64_t *map, size_t bits) {
    return bitmapNext(map, bits, 0) == bits;
}

#define BITMAP_FOR_EACH(bit, map, bits)                                                                                \
    for (size_t bit = bitmapNext((map), (bits), 0); bit < (bits); bit = bitmapNext((map), (bits), bit + 1))

// The set bits among the first bits as Linux's %*pbl writes a CPU list, "0-3,5": runs as first-last, joined by
// commas. As formatText: at most size bytes, ending in '\0', and the length the whole list needs.
size_t bitmapFormatList(char *text, size_t size, const uint64_t *map, size_t bits);
