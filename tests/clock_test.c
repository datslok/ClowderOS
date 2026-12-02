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

// A counter read just before the base (another core's, a little behind) reads as the base, not 584 years on.
TEST(cyclesBeforeTheBaseReadAsTheBase) {
    struct Clock clock = {};
    clockSetRate(&clock, 0, ONE_GHZ);
    clockSetRate(&clock, 5000, 2 * ONE_GHZ);
    CHECK_EQUAL(clockRead(&clock, 4000), 5000);
}
