#include "lib/random.h"
#include "lib/sort.h"
#include "test.h"

#include <stdint.h>

static int compareWords(const void *left, const void *right) {
    uint32_t a = *(const uint32_t *)left;
    uint32_t b = *(const uint32_t *)right;
    return (a > b) - (a < b);
}

static bool ascending(const uint32_t *values, size_t count) {
    for (size_t index = 1; index < count; index++) {
        if (values[index - 1] > values[index]) {
            return false;
        }
    }
    return true;
}

TEST(sortOrdersWordsAscending) {
    uint32_t values[] = {5, 3, 9, 1, 7, 2, 8};
    sort(values, 7, sizeof(values[0]), compareWords);
    const uint32_t expected[] = {1, 2, 3, 5, 7, 8, 9};
    for (size_t index = 0; index < 7; index++) {
        CHECK_EQUAL(values[index], expected[index]);
    }
}

TEST(sortKeepsEveryDuplicate) {
    uint32_t values[] = {4, 1, 4, 1, 4, 0};
    sort(values, 6, sizeof(values[0]), compareWords);
    const uint32_t expected[] = {0, 1, 1, 4, 4, 4};
    for (size_t index = 0; index < 6; index++) {
        CHECK_EQUAL(values[index], expected[index]);
    }
}

TEST(sortTakesNoneOneAndSortedOrReversedRuns) {
    sort(nullptr, 0, sizeof(uint32_t), compareWords);
    uint32_t one = 42;
    sort(&one, 1, sizeof(one), compareWords);
    CHECK_EQUAL(one, 42u);
    uint32_t values[100];
    for (uint32_t index = 0; index < 100; index++) {
        values[index] = 99 - index;
    }
    sort(values, 100, sizeof(values[0]), compareWords);
    CHECK(ascending(values, 100));
    CHECK_EQUAL(values[0], 0u);
    sort(values, 100, sizeof(values[0]), compareWords);
    CHECK_EQUAL(values[99], 99u);
}

// Elements wider than a word move whole, as a core's records would.
struct Pair {
    uint32_t key;
    uint64_t payload;
    uint8_t tail[3];
};

static int compareKeys(const void *left, const void *right) {
    return compareWords(&((const struct Pair *)left)->key, &((const struct Pair *)right)->key);
}

TEST(sortMovesWholeElements) {
    struct Pair pairs[5];
    for (uint32_t index = 0; index < 5; index++) {
        pairs[index] = (struct Pair){.key = 5 - index, .payload = (5 - index) * 1000, .tail = {(uint8_t)(5 - index)}};
    }
    sort(pairs, 5, sizeof(pairs[0]), compareKeys);
    for (uint32_t index = 0; index < 5; index++) {
        CHECK_EQUAL(pairs[index].key, index + 1);
        CHECK_EQUAL(pairs[index].payload, (index + 1) * 1000u);
        CHECK_EQUAL(pairs[index].tail[0], index + 1);
    }
}

// Random runs of every length to 300 against the property: ascending, and the same values (their sum and xor).
TEST(sortOrdersRandomRuns) {
    struct Random random;
    uint8_t seed[RANDOM_SEED_SIZE] = {7};
    randomSeed(&random, seed);
    static uint32_t values[300];
    for (size_t count = 0; count <= 300; count++) {
        uint64_t sum = 0;
        uint32_t mixed = 0;
        for (size_t index = 0; index < count; index++) {
            values[index] = randomBelow(&random, 50);
            sum += values[index];
            mixed ^= values[index];
        }
        sort(values, count, sizeof(values[0]), compareWords);
        CHECK(ascending(values, count));
        for (size_t index = 0; index < count; index++) {
            sum -= values[index];
            mixed ^= values[index];
        }
        CHECK_EQUAL(sum, 0u);
        CHECK_EQUAL(mixed, 0u);
    }
}
