#include "lib/memory.h"
#include "test.h"

// Every size up to MOST_SIZE at every pair of offsets below OFFSETS, so each alignment and each tail is met; GUARD
// bytes on each side must stay as they were.
static constexpr size_t MOST_SIZE = 256;
static constexpr size_t OFFSETS = 16;
static constexpr size_t GUARD = 32;
static constexpr size_t ROOM = GUARD + OFFSETS + MOST_SIZE + GUARD;

// Called through volatile pointers, so the compiler cannot put its own copy of the function in place of the call:
// the kernel's functions are the ones run.
static void *(*volatile setMemory)(void *, int, size_t) = memset;
static void *(*volatile copyMemory)(void *restrict, const void *restrict, size_t) = memcpy;
static void *(*volatile moveMemory)(void *, const void *, size_t) = memmove;
static int (*volatile compareMemory)(const void *, const void *, size_t) = memcmp;

// The first case that went wrong, its size and offsets; found false when none did.
struct Case {
    bool found;
    size_t size;
    size_t to;
    size_t from;
};

// Bytes from a fixed seed (a linear congruential generator), different at every place, so a byte copied from the
// wrong place shows. The expected results are built through volatile, as here, so the compiler cannot turn them into
// calls of the very code tested.
static void fillPattern(unsigned char *bytes, size_t size, uint32_t seed) {
    for (size_t index = 0; index < size; index++) {
        seed = seed * 1664525u + 1013904223u;
        bytes[index] = (unsigned char)(seed >> 24);
    }
}

static void copyBytes(unsigned char *to, const unsigned char *from, size_t size) {
    for (size_t index = 0; index < size; index++) {
        ((volatile unsigned char *)to)[index] = ((const volatile unsigned char *)from)[index];
    }
}

static bool sameBytes(const unsigned char *left, const unsigned char *right, size_t size) {
    for (size_t index = 0; index < size; index++) {
        if (((const volatile unsigned char *)left)[index] != ((const volatile unsigned char *)right)[index]) {
            return false;
        }
    }
    return true;
}

static void checkNoCase(struct Case wrong) {
    if (wrong.found) {
        CHECK_EQUAL(wrong.size, SIZE_MAX);
        CHECK_EQUAL(wrong.to, SIZE_MAX);
        CHECK_EQUAL(wrong.from, SIZE_MAX);
    }
}

TEST(memsetFillsEverySizeAtEveryOffset) {
    struct Case wrong = {};
    for (size_t size = 0; size <= MOST_SIZE && !wrong.found; size++) {
        for (size_t to = 0; to < OFFSETS && !wrong.found; to++) {
            unsigned char actual[ROOM];
            unsigned char expected[ROOM];
            fillPattern(actual, ROOM, (uint32_t)size);
            copyBytes(expected, actual, ROOM);
            for (size_t index = 0; index < size; index++) {
                ((volatile unsigned char *)expected)[GUARD + to + index] = 0xa5;
            }
            void *result = setMemory(actual + GUARD + to, 0xa5, size);
            if (result != actual + GUARD + to || !sameBytes(actual, expected, ROOM)) {
                wrong = (struct Case){.found = true, .size = size, .to = to};
            }
        }
    }
    checkNoCase(wrong);
}

// C's rule: the value is converted to unsigned char.
TEST(memsetUsesTheValuesLowByte) {
    unsigned char bytes[4] = {};
    setMemory(bytes, 0x1ab, sizeof(bytes));
    CHECK_EQUAL(bytes[0], 0xab);
    CHECK_EQUAL(bytes[3], 0xab);
    setMemory(bytes, -1, sizeof(bytes));
    CHECK_EQUAL(bytes[1], 0xff);
}

// Copies with copy, from source offset from to destination offset to, against a byte loop: the result returned, the
// bytes copied, the guards kept.
static bool copyIsRight(void *(*copy)(void *, const void *, size_t), size_t size, size_t to, size_t from) {
    unsigned char source[ROOM];
    unsigned char actual[ROOM];
    unsigned char expected[ROOM];
    fillPattern(source, ROOM, 1);
    fillPattern(actual, ROOM, 2);
    copyBytes(expected, actual, ROOM);
    copyBytes(expected + GUARD + to, source + GUARD + from, size);
    void *result = copy(actual + GUARD + to, source + GUARD + from, size);
    return result == actual + GUARD + to && sameBytes(actual, expected, ROOM);
}

static struct Case firstWrongCopy(void *(*copy)(void *, const void *, size_t)) {
    for (size_t size = 0; size <= MOST_SIZE; size++) {
        for (size_t to = 0; to < OFFSETS; to++) {
            for (size_t from = 0; from < OFFSETS; from++) {
                if (!copyIsRight(copy, size, to, from)) {
                    return (struct Case){.found = true, .size = size, .to = to, .from = from};
                }
            }
        }
    }
    return (struct Case){};
}

static void *copyApart(void *to, const void *from, size_t size) {
    return copyMemory(to, from, size);
}

TEST(memcpyCopiesEverySizeAtEveryPairOfOffsets) {
    checkNoCase(firstWrongCopy(copyApart));
}

TEST(memmoveCopiesEverySizeAtEveryPairOfOffsets) {
    checkNoCase(firstWrongCopy(moveMemory));
}

// Moves size bytes within one buffer, from offset from to offset to, overlapping: the result is what the source held
// before the move, as if copied through a buffer between.
static bool moveIsRight(size_t size, size_t to, size_t from) {
    unsigned char actual[ROOM + MOST_SIZE];
    unsigned char expected[ROOM + MOST_SIZE];
    fillPattern(actual, sizeof(actual), 3);
    copyBytes(expected, actual, sizeof(actual));
    unsigned char between[MOST_SIZE];
    copyBytes(between, actual + GUARD + from, size);
    copyBytes(expected + GUARD + to, between, size);
    void *result = moveMemory(actual + GUARD + to, actual + GUARD + from, size);
    return result == actual + GUARD + to && sameBytes(actual, expected, sizeof(actual));
}

// The destination after the source and before it, at every distance up to the size, so both directions overlap.
TEST(memmoveCopiesOverlappingBytesBothWays) {
    struct Case wrong = {};
    for (size_t size = 0; size <= MOST_SIZE && !wrong.found; size++) {
        for (size_t distance = 0; distance <= size && distance < OFFSETS + MOST_SIZE && !wrong.found; distance++) {
            if (!moveIsRight(size, distance, 0)) {
                wrong = (struct Case){.found = true, .size = size, .to = distance, .from = 0};
            } else if (!moveIsRight(size, 0, distance)) {
                wrong = (struct Case){.found = true, .size = size, .to = 0, .from = distance};
            }
        }
    }
    checkNoCase(wrong);
}

TEST(memcmpOfEqualBytesOrNoneIsZero) {
    unsigned char left[MOST_SIZE];
    unsigned char right[MOST_SIZE];
    fillPattern(left, MOST_SIZE, 4);
    copyBytes(right, left, MOST_SIZE);
    CHECK_EQUAL(compareMemory(left, right, MOST_SIZE), 0);
    CHECK_EQUAL(compareMemory(left, left + 1, 0), 0);
}

// One byte differs, at every place of every size at every offset: the sign follows it, and bytes after it do not
// count.
TEST(memcmpFollowsTheFirstDifferingByte) {
    struct Case wrong = {};
    for (size_t size = 1; size <= MOST_SIZE / 4 && !wrong.found; size++) {
        for (size_t from = 0; from < OFFSETS && !wrong.found; from++) {
            for (size_t place = 0; place < size && !wrong.found; place++) {
                unsigned char left[OFFSETS + MOST_SIZE];
                unsigned char right[OFFSETS + MOST_SIZE];
                fillPattern(left, sizeof(left), 5);
                copyBytes(right, left, sizeof(left));
                left[from + place] = 0x10;
                right[from + place] = 0x20;
                // A later difference the other way, which must not decide.
                if (place + 1 < size) {
                    left[from + place + 1] = 0xff;
                    right[from + place + 1] = 0x00;
                }
                if (compareMemory(left + from, right + from, size) >= 0 ||
                    compareMemory(right + from, left + from, size) <= 0) {
                    wrong = (struct Case){.found = true, .size = size, .to = place, .from = from};
                }
            }
        }
    }
    checkNoCase(wrong);
}

// 0x80 is above 0x01 as unsigned char, though below it as a signed one.
TEST(memcmpReadsBytesAsUnsigned) {
    const unsigned char high[] = {0x80};
    const unsigned char low[] = {0x01};
    CHECK(compareMemory(high, low, 1) > 0);
    CHECK(compareMemory(low, high, 1) < 0);
}
