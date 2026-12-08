#include "lib/random.h"
#include "mm/layout.h"
#include "mm/page_array.h"
#include "test.h"

// Where KASLR puts the direct map, vmalloc and the page array, Linux's kernel_randomize_memory walk
// (docs/research/KASLR.md): the picks are a test's choice here, the kernel's generator at boot.

static constexpr uint64_t GIB = 1ull << 30;
static constexpr uint64_t TIB = 1ull << 40;

static uint32_t pickLowest(void *, uint32_t) {
    return 0;
}

static uint32_t pickHighest(void *, uint32_t bound) {
    return bound - 1;
}

static uint32_t pickRandom(void *context, uint32_t bound) {
    return randomBelow(context, bound);
}

// The rules every layout keeps: in order, on 1 GiB steps, a step apart, inside the space, sized for the RAM.
static bool layoutHolds(const struct KernelLayout *layout, uint64_t ramTop) {
    uint64_t directMapEnd = layout->directMapStart + layout->directMapSize;
    uint64_t vmallocEnd = layout->vmallocStart + VMALLOC_SIZE;
    return layout->directMapStart % GIB == 0 && layout->vmallocStart % GIB == 0 && layout->pageArrayStart % GIB == 0 &&
           layout->directMapStart >= LAYOUT_SPACE_START && directMapEnd + GIB <= layout->vmallocStart &&
           vmallocEnd + GIB <= layout->pageArrayStart &&
           layout->pageArrayStart + layout->pageArraySize <= LAYOUT_SPACE_END && layout->directMapSize >= ramTop &&
           layout->directMapSize % TIB == 0 &&
           layout->pageArraySize >= layout->directMapSize / PAGE_SIZE * sizeof(struct Page);
}

// nokaslr: the places the kernel always had, the direct map its whole 64 TiB.
TEST(theFixedLayoutIsTheOldOne) {
    CHECK_EQUAL(LAYOUT_FIXED.directMapStart, (uint64_t)0xffff800000000000);
    CHECK_EQUAL(LAYOUT_FIXED.directMapSize, 64 * TIB);
    CHECK_EQUAL(LAYOUT_FIXED.vmallocStart, (uint64_t)0xffffc00000000000);
    CHECK_EQUAL(LAYOUT_FIXED.pageArrayStart, (uint64_t)0xffffe00000000000);
    CHECK_EQUAL(LAYOUT_FIXED.pageArraySize, TIB);
    // Asterinas's layout: the regions touch, with no step between them, but never overlap.
    CHECK(LAYOUT_FIXED.directMapStart + LAYOUT_FIXED.directMapSize <= LAYOUT_FIXED.vmallocStart);
    CHECK(LAYOUT_FIXED.vmallocStart + VMALLOC_SIZE <= LAYOUT_FIXED.pageArrayStart);
    CHECK(LAYOUT_FIXED.pageArrayStart + LAYOUT_FIXED.pageArraySize <= LAYOUT_SPACE_END);
}

// Linux's sizes: the direct map RAM's top in whole TiB, the page array its records in whole TiB.
TEST(theDirectMapIsSizedToTheRam) {
    struct KernelLayout layout;
    layoutRandomize(&layout, 32 * GIB, pickLowest, nullptr);
    CHECK_EQUAL(layout.directMapSize, TIB);
    CHECK_EQUAL(layout.pageArraySize, TIB);
    layoutRandomize(&layout, 3 * TIB + 4096, pickLowest, nullptr);
    CHECK_EQUAL(layout.directMapSize, 4 * TIB);
    layoutRandomize(&layout, 100 * TIB, pickLowest, nullptr);
    CHECK_EQUAL(layout.directMapSize, 64 * TIB);
    CHECK_EQUAL(layout.pageArraySize, TIB);
}

// The lowest picks pack the regions from the space's start, a step apart.
TEST(theLowestPicksPackTheRegionsAtTheStart) {
    struct KernelLayout layout;
    layoutRandomize(&layout, 32 * GIB, pickLowest, nullptr);
    CHECK_EQUAL(layout.directMapStart, LAYOUT_SPACE_START);
    CHECK_EQUAL(layout.vmallocStart, LAYOUT_SPACE_START + TIB + GIB);
    CHECK_EQUAL(layout.pageArrayStart, LAYOUT_SPACE_START + TIB + GIB + VMALLOC_SIZE + GIB);
    CHECK(layoutHolds(&layout, 32 * GIB));
}

// The highest use all the room: the page array ends at the space's end, never past it. Linux's pool leaves out the
// gaps between regions, so its last could reach 2 GiB beyond.
TEST(theHighestPicksEndAtTheSpacesEnd) {
    struct KernelLayout layout;
    layoutRandomize(&layout, 32 * GIB, pickHighest, nullptr);
    CHECK_EQUAL(layout.pageArrayStart + layout.pageArraySize, LAYOUT_SPACE_END);
    CHECK(layoutHolds(&layout, 32 * GIB));
    // Linux's shares: the first region may take only a third of the room, so the others can move too.
    CHECK_EQUAL(layout.directMapStart, LAYOUT_SPACE_START + layout.room / 3 / GIB * GIB);
    layoutRandomize(&layout, 64 * TIB, pickHighest, nullptr);
    CHECK_EQUAL(layout.pageArrayStart + layout.pageArraySize, LAYOUT_SPACE_END);
    CHECK(layoutHolds(&layout, 64 * TIB));
}

// The room the regions move in, beyond their sizes and gaps: about 93 TiB with 32 GiB of RAM, so each region has
// about 31,000 places (15 bits), Linux's "30,000 on average".
TEST(theRoomIsWhatTheRegionsLeave) {
    struct KernelLayout layout;
    layoutRandomize(&layout, 32 * GIB, pickLowest, nullptr);
    CHECK_EQUAL(layout.room, LAYOUT_SPACE_END - LAYOUT_SPACE_START - TIB - VMALLOC_SIZE - TIB - 2 * GIB);
    CHECK_EQUAL(LAYOUT_FIXED.room, (uint64_t)0);
}

static constexpr uint64_t MIB = 1ull << 20;
static constexpr uint64_t TOP = KERNEL_VIRTUAL_BASE;

// The safe return's stretch: the last 2 MiB never, as error values are addresses there.
TEST(theSafeReturnLiesInAnyFree2MibOfTheKernels2Gib) {
    // A kernel in the second and third.
    uint64_t start = TOP + 3 * MIB;
    uint64_t end = TOP + 4 * MIB + 1;
    CHECK_EQUAL(layoutSafeReturn(start, end, pickLowest, nullptr), TOP);
    CHECK_EQUAL(layoutSafeReturn(start, end, pickHighest, nullptr), TOP + 2044 * MIB);
    // In the first, ending with it.
    CHECK_EQUAL(layoutSafeReturn(TOP, TOP + 2 * MIB, pickLowest, nullptr), TOP + 2 * MIB);
    // In the last one allowed.
    CHECK_EQUAL(layoutSafeReturn(TOP + 2045 * MIB, TOP + 2046 * MIB, pickHighest, nullptr), TOP + 2042 * MIB);
    // Into the last, up to the top.
    CHECK_EQUAL(layoutSafeReturn(TOP + 2045 * MIB, TOP + 2047 * MIB, pickHighest, nullptr), TOP + 2042 * MIB);
}

static uint32_t pickNumber(void *context, uint32_t bound) {
    CHECK_EQUAL(bound, 1021u);
    return *(const uint32_t *)context;
}

TEST(everyPickGivesTheSafeReturnAPlaceOfItsOwn) {
    uint64_t start = TOP + 101 * MIB;
    uint64_t end = start + 2 * MIB;
    uint64_t before = 0;
    for (uint32_t number = 0; number < 1021; number++) {
        uint64_t place = layoutSafeReturn(start, end, pickNumber, &number);
        REQUIRE(place % (2 * MIB) == 0 && place >= TOP && place > before);
        REQUIRE(place + 2 * MIB <= start || place >= end);
        before = place;
    }
}

// Random picks, a fixed seed: every layout keeps the rules, at every RAM size, and the regions land in many places.
TEST(randomLayoutsKeepTheRulesAndSpread) {
    struct Random random;
    const uint8_t seed[RANDOM_SEED_SIZE] = {29};
    randomSeed(&random, seed);
    const uint64_t ramTops[] = {GIB / 2, 32 * GIB, 2 * TIB, 63 * TIB + 1, 64 * TIB};
    static uint64_t starts[1000];
    for (size_t top = 0; top < sizeof(ramTops) / sizeof(ramTops[0]); top++) {
        for (size_t draw = 0; draw < 1000; draw++) {
            struct KernelLayout layout;
            layoutRandomize(&layout, ramTops[top], pickRandom, &random);
            REQUIRE(layoutHolds(&layout, ramTops[top]));
            starts[draw] = layout.vmallocStart;
        }
    }
    size_t distinct = 0;
    for (size_t draw = 0; draw < 1000; draw++) {
        bool seen = false;
        for (size_t earlier = 0; earlier < draw && !seen; earlier++) {
            seen = starts[earlier] == starts[draw];
        }
        distinct += seen ? 0 : 1;
    }
    CHECK(distinct > 950);
}
