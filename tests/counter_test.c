#include "test.h"
#include "time/counter.h"

// A counter whose reads are given in turn; the race hook stands in for another core moving the stretch's last value
// while this core reads.
struct FakeCounter {
    const uint64_t *values;
    unsigned next;
    struct CounterStretch *raceStretch;
    uint64_t raceLast;
};

static uint64_t fakeRead(void *context) {
    struct FakeCounter *fake = context;
    if (fake->raceStretch != nullptr) {
        fake->raceStretch->last = fake->raceLast;
    }
    return fake->values[fake->next++];
}

static struct ClockCounter counter24(struct FakeCounter *fake) {
    return (struct ClockCounter){
        .name = "acpi_pm", .read = fakeRead, .context = fake, .mask = 0xffffff, .hz = 3'579'545};
}

// The 24-bit PM timer across two wraps: each read is the last plus how far it moved, so time never goes back.
TEST(aNarrowCounterIsStretchedAcrossItsWraps) {
    const uint64_t values[] = {0x100, 0x500000, 0xa00000, 0xf00000, 0x200000, 0x700000, 0xc00000, 0x000010};
    struct FakeCounter fake = {.values = values};
    struct ClockCounter counter = counter24(&fake);
    struct CounterStretch stretch = {};
    const uint64_t expected[] = {0x100, 0x500000, 0xa00000, 0xf00000, 0x1200000, 0x1700000, 0x1c00000, 0x2000010};
    for (unsigned i = 0; i < 8; i++) {
        CHECK_EQUAL(counterRead(&stretch, &counter), expected[i]);
    }
}

// The last value moves only once a read is a quarter wrap past it, so readers rarely write the shared line.
TEST(theStretchMovesOnlyAQuarterWrapAtATime) {
    const uint64_t values[] = {0x3fffff, 0x400000, 0x7fffff};
    struct FakeCounter fake = {.values = values};
    struct ClockCounter counter = counter24(&fake);
    struct CounterStretch stretch = {};
    counterRead(&stretch, &counter);
    CHECK_EQUAL(stretch.last, 0u);
    counterRead(&stretch, &counter);
    CHECK_EQUAL(stretch.last, 0x400000u);
    counterRead(&stretch, &counter);
    CHECK_EQUAL(stretch.last, 0x400000u);
}

// Another core moves last past this read's value while it reads: the stretch uses the last loaded before the read,
// not the newer one, which would put the value a whole wrap ahead.
TEST(aStretchMovedByAnotherCoreMeanwhileIsNotUsed) {
    const uint64_t values[] = {0x000100};
    struct CounterStretch stretch = {.last = 0x1fff000};
    struct FakeCounter fake = {.values = values, .raceStretch = &stretch, .raceLast = 0x2000200};
    struct ClockCounter counter = counter24(&fake);
    CHECK_EQUAL(counterRead(&stretch, &counter), 0x2000100u);
    CHECK_EQUAL(stretch.last, 0x2000200u);
}

TEST(aSixtyFourBitCounterIsReadAsItIs) {
    const uint64_t values[] = {0x123456789abcdef0, 0xfffffffffffffff0};
    struct FakeCounter fake = {.values = values};
    struct ClockCounter counter = {.name = "hpet", .read = fakeRead, .context = &fake, .mask = UINT64_MAX, .hz = 1};
    struct CounterStretch stretch = {};
    CHECK_EQUAL(counterRead(&stretch, &counter), 0x123456789abcdef0u);
    CHECK_EQUAL(counterRead(&stretch, &counter), 0xfffffffffffffff0u);
}

// How often the clock's timer must read: half of 2^24 ticks at 3.58 MHz is 2.34 s; half of 2^32 at 14.318 MHz is
// 150 s; a 64-bit counter never.
TEST(halfAWrapIsTheTimersPeriod) {
    struct ClockCounter pm24 = {.mask = 0xffffff, .hz = 3'579'545};
    struct ClockCounter pm32 = {.mask = UINT32_MAX, .hz = 3'579'545};
    struct ClockCounter hpet32 = {.mask = UINT32_MAX, .hz = 14'318'179};
    struct ClockCounter hpet64 = {.mask = UINT64_MAX, .hz = 100'000'000};
    CHECK_EQUAL(counterHalfWrap_ns(&pm24), 2'343'484'437u);
    CHECK_EQUAL(counterHalfWrap_ns(&pm32), 599'932'015'940u);
    CHECK_EQUAL(counterHalfWrap_ns(&hpet32), 149'983'014'460u);
    CHECK_EQUAL(counterHalfWrap_ns(&hpet64), 0u);
}
