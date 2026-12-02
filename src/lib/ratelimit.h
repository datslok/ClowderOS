// Linux's printk_ratelimited (lib/ratelimit.c, ___ratelimit): at most burst lines an interval from a call site, so a
// storm (of NMIs, say) cannot flood the log; the first line after an interval says how many were held back. Pure: the
// time is the caller's. Cost: a compare and a count a line.
#pragma once

#include <stdint.h>

// Linux's DEFAULT_RATELIMIT_INTERVAL (5 s) and DEFAULT_RATELIMIT_BURST (10).
static constexpr uint64_t RATE_LIMIT_INTERVAL_NS = 5'000'000'000;
static constexpr unsigned RATE_LIMIT_BURST = 10;

struct RateLimit {
    uint64_t interval_ns;
    unsigned burst;
    // The interval's start, set by its first line.
    uint64_t begin_ns;
    bool started;
    unsigned printed;
    unsigned missed;
};

#define RATE_LIMIT_DEFAULT {.interval_ns = RATE_LIMIT_INTERVAL_NS, .burst = RATE_LIMIT_BURST}

// Whether a line at now_ns may print. When an interval has ended with lines held back, *suppressed is set to their
// count for the caller to report first, as Linux's "%s: %d callbacks suppressed"; else it is left alone. An interval
// of 0 allows every line, a burst of 0 none, as Linux's.
bool rateLimitAllows(struct RateLimit *limit, uint64_t now_ns, unsigned *suppressed);
