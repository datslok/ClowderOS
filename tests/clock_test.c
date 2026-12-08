// The clock's arithmetic (time/clock.h): cycles to nanoseconds by one multiply, continuous when the rate changes.
#include "test.h"
#include "time/clock.h"

static constexpr uint64_t ONE_GHZ = 1'000'000'000;

TEST(aClockWithoutRateReadsZero) {
    struct Clock clock = {};
    CHECK_EQUAL(clockRead(&clock, 123456789), 0);
}

TEST(theTimeCountsFromTheBase) {
    struct Clock clock = {};
    clockSetRate(&clock, 1000, ONE_GHZ);
    CHECK_EQUAL(clockRead(&clock, 1000), 0);
    CHECK_EQUAL(clockRead(&clock, 1000 + 12345), 12345);
}

TEST(aSpanIsItsCyclesAtTheRateWhereverTheBaseIs) {
    struct Clock clock = {};
    clockSetRate(&clock, 1000, 2 * ONE_GHZ);
    struct ClockBase base = clockReadBase(&clock);
    CHECK_EQUAL(clockSpan(&base, 500), 250);
}

// At 2.4 GHz the multiplier is 1789569706.67: rounded, 1000 s read 186 ns long; cut, they would read 372 ns short.
TEST(theMultiplierIsRounded) {
    struct Clock clock = {};
    clockSetRate(&clock, 0, 2'400'000'000);
    uint64_t thousandSeconds = clockRead(&clock, 2'400'000'000'000);
    CHECK_EQUAL(thousandSeconds, 1000 * ONE_GHZ + 186);
}

// 1.2 × 10^19 cycles at 4 GHz, 95 years: past 2^64 multiplied, so the product must be 128 bits wide.
TEST(aCenturyOfCyclesDoesNotOverflow) {
    struct Clock clock = {};
    clockSetRate(&clock, 0, 4 * ONE_GHZ);
    CHECK_EQUAL(clockRead(&clock, 12'000'000'000'000'000'000u), 3'000'000'000'000'000'000u);
}

// A refined rate takes over from where the old one had reached, so time neither jumps nor goes back.
TEST(aNewRateKeepsTheTimeContinuous) {
    struct Clock clock = {};
    clockSetRate(&clock, 0, 2 * ONE_GHZ);
    clockSetRate(&clock, 2 * ONE_GHZ, ONE_GHZ);
    CHECK_EQUAL(clock.hz, ONE_GHZ);
    CHECK_EQUAL(clockRead(&clock, 2 * ONE_GHZ), ONE_GHZ);
    CHECK_EQUAL(clockRead(&clock, 3 * ONE_GHZ), 2 * ONE_GHZ);
}

// A timer's deadline in cycles: the first count reading the time or later, at rates whose multiplier rounds either
// way, so a deadline timer never fires early and never later than one cycle past.
TEST(clockCyclesIsTheFirstCountReadingTheTime) {
    const uint64_t rates[] = {2'400'000'000, 3'999'999'997, 1'000'000'007, 3'579'545};
    for (size_t r = 0; r < sizeof(rates) / sizeof(rates[0]); r++) {
        struct Clock clock = {};
        clockSetRate(&clock, 777, rates[r]);
        const uint64_t times[] = {1, 999, 1'000'000, 1'000 * ONE_GHZ + 3, 400'000 * ONE_GHZ + 12'345};
        for (size_t t = 0; t < sizeof(times) / sizeof(times[0]); t++) {
            uint64_t cycles = clockCycles(&clock, times[t]);
            CHECK(clockRead(&clock, cycles) >= times[t]);
            CHECK(clockRead(&clock, cycles - 1) < times[t]);
        }
    }
}

TEST(clockCyclesOfThePastIsTheBase) {
    struct Clock clock = {};
    clockSetRate(&clock, 0, ONE_GHZ);
    clockSetRate(&clock, 5000, 2 * ONE_GHZ);
    CHECK_EQUAL(clockCycles(&clock, 4000), 5000);
    CHECK_EQUAL(clockCycles(&clock, 5000), 5000);
}

// Before a rate, and past 2^64 cycles (2^64 ns at 4 GHz), there is no such count: never.
TEST(clockCyclesPastTheCounterIsNever) {
    struct Clock clock = {};
    CHECK_EQUAL(clockCycles(&clock, 1), UINT64_MAX);
    clockSetRate(&clock, 0, 4 * ONE_GHZ);
    CHECK_EQUAL(clockCycles(&clock, UINT64_MAX), UINT64_MAX);
    clockSetRate(&clock, UINT64_MAX - 10, 4 * ONE_GHZ);
    CHECK_EQUAL(clockCycles(&clock, clockRead(&clock, UINT64_MAX - 10) + 100), UINT64_MAX);
}

// A counter read just before the base (another core's, a little behind) reads as the base, not 584 years on.
TEST(cyclesBeforeTheBaseReadAsTheBase) {
    struct Clock clock = {};
    clockSetRate(&clock, 0, ONE_GHZ);
    clockSetRate(&clock, 5000, 2 * ONE_GHZ);
    CHECK_EQUAL(clockRead(&clock, 4000), 5000);
}

// An NMI may come while its own core is changing the rate: Linux's latch keeps two copies, so a read in the middle of
// a change takes the copy not being written and never waits for the writer, which cannot go on until it returns.
TEST(aReadInTheMiddleOfAChangeTakesTheWholeCopy) {
    struct Clock clock = {};
    clockSetRate(&clock, 0, ONE_GHZ);
    // The writer stopped after the sequence's first step: the first copy half written, the second the old one.
    clock.sequence++;
    clock.copies[0] = (struct ClockBase){.cycles = 77, .ns = 999, .mult = 3};
    CHECK_EQUAL(clockRead(&clock, 5000), 5000);
    // Stopped after the second step: the first copy holds the new rate, whole; the second is being written.
    clock.sequence++;
    clock.copies[0] = (struct ClockBase){.cycles = 0, .ns = 0, .mult = 2ull << CLOCK_SHIFT};
    clock.copies[1] = (struct ClockBase){.cycles = 77, .ns = 999, .mult = 3};
    CHECK_EQUAL(clockRead(&clock, 5000), 10000);
}
