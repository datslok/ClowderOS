#include <string.h>

#include "lib/bitmap.h"
#include "test.h"

// Bitmaps of cores (lib/bitmap.h), past one word, as a machine with more than 64 cores needs.

TEST(aBitmapsWordsCoverEveryBit) {
    CHECK_EQUAL(bitmapWords(0), 0);
    CHECK_EQUAL(bitmapWords(1), 1);
    CHECK_EQUAL(bitmapWords(64), 1);
    CHECK_EQUAL(bitmapWords(65), 2);
}

TEST(setBitsAreFoundInOrderAcrossWords) {
    uint64_t map[3] = {0};
    bitmapSet(map, 3);
    bitmapSet(map, 64);
    bitmapSet(map, 130);
    CHECK(bitmapTest(map, 64));
    CHECK(!bitmapTest(map, 63));
    CHECK_EQUAL(bitmapNext(map, 140, 0), 3);
    CHECK_EQUAL(bitmapNext(map, 140, 4), 64);
    CHECK_EQUAL(bitmapNext(map, 140, 65), 130);
    CHECK_EQUAL(bitmapNext(map, 140, 131), 140);
}

TEST(aClearedBitIsGoneAndTheMapEmptiesWithTheLast) {
    uint64_t map[2] = {0};
    CHECK(bitmapEmpty(map, 100));
    bitmapSet(map, 70);
    CHECK(!bitmapEmpty(map, 100));
    bitmapClear(map, 70);
    CHECK(!bitmapTest(map, 70));
    CHECK(bitmapEmpty(map, 100));
}

// Bits past the map's size in its last word are not among its items.
TEST(bitsPastTheSizeAreNotFound) {
    uint64_t map[1] = {0};
    bitmapSet(map, 12);
    CHECK_EQUAL(bitmapNext(map, 10, 0), 10);
    CHECK(bitmapEmpty(map, 10));
}

TEST(aCountTakesOnlyTheBitsInsideTheSize) {
    uint64_t map[2] = {0};
    bitmapSet(map, 1);
    bitmapSet(map, 63);
    bitmapSet(map, 64);
    bitmapSet(map, 100);
    CHECK_EQUAL(bitmapCount(map, 128), 4);
    CHECK_EQUAL(bitmapCount(map, 64), 2);
    CHECK_EQUAL(bitmapCount(map, 100), 3);
    CHECK_EQUAL(bitmapCount(map, 0), 0);
}

TEST(forEachVisitsEverySetBit) {
    uint64_t map[2] = {0};
    bitmapSet(map, 0);
    bitmapSet(map, 63);
    bitmapSet(map, 127);
    size_t seen[4] = {0};
    size_t count = 0;
    BITMAP_FOR_EACH(bit, map, 128) {
        seen[count++] = bit;
    }
    CHECK_EQUAL(count, 3);
    CHECK_EQUAL(seen[0], 0);
    CHECK_EQUAL(seen[1], 63);
    CHECK_EQUAL(seen[2], 127);
}

// Linux's %*pbl: runs of set bits as "first-last", single ones alone, joined by commas; across words.
TEST(aBitmapPrintsAsLinuxsCpuList) {
    uint64_t map[3] = {0};
    char text[64];
    CHECK_EQUAL(bitmapFormatList(text, sizeof(text), map, 140), (size_t)0);
    CHECK_EQUAL(text, "");
    for (size_t bit = 1; bit <= 3; bit++) {
        bitmapSet(map, bit);
    }
    bitmapSet(map, 5);
    for (size_t bit = 63; bit <= 65; bit++) {
        bitmapSet(map, bit);
    }
    bitmapSet(map, 139);
    CHECK_EQUAL(bitmapFormatList(text, sizeof(text), map, 140), strlen("1-3,5,63-65,139"));
    CHECK_EQUAL(text, "1-3,5,63-65,139");
}

// A list longer than the room is cut, ending in '\0', and the length it needs returned, as formatText's.
TEST(aCpuListTooLongIsCut) {
    uint64_t map[1] = {0b10101};
    char text[4];
    CHECK_EQUAL(bitmapFormatList(text, sizeof(text), map, 8), strlen("0,2,4"));
    CHECK_EQUAL(text, "0,2");
}
