// Linux's rate limit (lib/ratelimit.h): at most burst lines an interval, the held-back ones counted and reported.
#include "lib/ratelimit.h"
#include "test.h"

static constexpr uint64_t SECOND_NS = 1'000'000'000;

// Linux's DEFAULT_RATELIMIT_INTERVAL and BURST: 10 lines in 5 s.
TEST(theDefaultIsTenLinesInFiveSeconds) {
    struct RateLimit limit = RATE_LIMIT_DEFAULT;
    unsigned suppressed = 0;
    for (unsigned line = 0; line < 10; line++) {
        CHECK(rateLimitAllows(&limit, SECOND_NS + line, &suppressed));
    }
    CHECK(!rateLimitAllows(&limit, SECOND_NS + 10, &suppressed));
    CHECK(!rateLimitAllows(&limit, 6 * SECOND_NS, &suppressed));
    CHECK_EQUAL(suppressed, 0u);
}

// The interval counts from the first line; once it has passed, the next line prints and says how many were held back
// (Linux's "%s: %d callbacks suppressed"), once.
TEST(aNewIntervalReportsWhatWasHeldBack) {
    struct RateLimit limit = {.interval_ns = SECOND_NS, .burst = 1};
    unsigned suppressed = 0;
    CHECK(rateLimitAllows(&limit, 0, &suppressed));
    CHECK(!rateLimitAllows(&limit, 1, &suppressed));
    CHECK(!rateLimitAllows(&limit, SECOND_NS, &suppressed));
    CHECK(rateLimitAllows(&limit, SECOND_NS + 1, &suppressed));
    CHECK_EQUAL(suppressed, 2u);
    CHECK(!rateLimitAllows(&limit, SECOND_NS + 2, &suppressed));
    CHECK(rateLimitAllows(&limit, 3 * SECOND_NS, &suppressed));
    CHECK_EQUAL(suppressed, 1u);
}

// Linux's: an interval of 0 lets everything through, a burst of 0 nothing.
TEST(noIntervalMeansNoLimitAndNoBurstMeansSilence) {
    struct RateLimit open = {.interval_ns = 0, .burst = 10};
    struct RateLimit shut = {.interval_ns = SECOND_NS, .burst = 0};
    unsigned suppressed = 0;
    for (unsigned line = 0; line < 100; line++) {
        CHECK(rateLimitAllows(&open, line, &suppressed));
        CHECK(!rateLimitAllows(&shut, line, &suppressed));
    }
}
