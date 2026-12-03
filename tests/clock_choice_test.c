#include "test.h"
#include "time/clock_choice.h"

static enum ClockSource choose(bool tscTrusted, bool hpet, bool pmTimer, enum ClockSource asked) {
    const struct ClockChoiceFacts facts = {.tscTrusted = tscTrusted, .hpet = hpet, .pmTimer = pmTimer, .asked = asked};
    return clockChoose(&facts).source;
}

// Linux's ratings: tsc 300, hpet 250, acpi_pm 200.
TEST(theBestCounterThatCanBeUsedIsTheClock) {
    CHECK_EQUAL(choose(true, true, true, CLOCK_NONE), CLOCK_TSC);
    CHECK_EQUAL(choose(false, true, true, CLOCK_NONE), CLOCK_HPET);
    CHECK_EQUAL(choose(false, false, true, CLOCK_NONE), CLOCK_PM_TIMER);
    CHECK_EQUAL(choose(true, false, false, CLOCK_NONE), CLOCK_TSC);
    CHECK_EQUAL(choose(false, false, false, CLOCK_NONE), CLOCK_NONE);
}

// clocksource= wins over the ratings when its counter can be used.
TEST(theCounterAskedForIsTheClockWhenItCanBe) {
    CHECK_EQUAL(choose(true, true, true, CLOCK_HPET), CLOCK_HPET);
    CHECK_EQUAL(choose(true, true, true, CLOCK_PM_TIMER), CLOCK_PM_TIMER);
    CHECK_EQUAL(choose(true, false, true, CLOCK_TSC), CLOCK_TSC);
    const struct ClockChoiceFacts facts = {.tscTrusted = true, .hpet = true, .pmTimer = true, .asked = CLOCK_HPET};
    CHECK(!clockChoose(&facts).askedRefused);
}

// Linux's "Override clocksource %s is unstable": an untrusted TSC, or a counter the machine lacks, is not the clock.
TEST(aCounterAskedForThatCannotBeUsedGivesWayToTheBest) {
    const struct ClockChoiceFacts tsc = {.hpet = true, .pmTimer = true, .asked = CLOCK_TSC};
    CHECK_EQUAL(clockChoose(&tsc).source, CLOCK_HPET);
    CHECK(clockChoose(&tsc).askedRefused);
    const struct ClockChoiceFacts hpet = {.tscTrusted = true, .pmTimer = true, .asked = CLOCK_HPET};
    CHECK_EQUAL(clockChoose(&hpet).source, CLOCK_TSC);
    CHECK(clockChoose(&hpet).askedRefused);
    const struct ClockChoiceFacts none = {.asked = CLOCK_PM_TIMER};
    CHECK_EQUAL(clockChoose(&none).source, CLOCK_NONE);
}
