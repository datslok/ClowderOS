// The clock's arithmetic: a cycle count to nanoseconds by one multiply, ns = baseNs + ((cycles - baseCycles) × mult)
// >> 32 with a 128-bit product, mult = 2^32 × 10^9 / hz rounded (docs/research/TIME.md). No overflow for 2^64 ns (584
// years), so nothing ever rebases it and no tick keeps it. Pure: the cycles are the caller's, so tests feed their own.
#pragma once

#include <stdint.h>

// The base and multiplier behind a sequence counter, odd while a new rate is written, so a reader on another core or
// in an interrupt never mixes an old base with a new multiplier (Linux's cyc2ns latch, one copy).
struct Clock {
    uint32_t sequence;
    uint64_t baseCycles;
    uint64_t baseNs;
    uint64_t mult;
    uint64_t hz;
};

static constexpr unsigned CLOCK_SHIFT = 32;
static constexpr uint64_t NS_PER_SECOND = 1'000'000'000;

// The time at cycles; 0 before a rate is set, and the base for cycles before it.
uint64_t clockRead(const struct Clock *clock, uint64_t cycles);

// The first cycle count at which the clock reads ns or later: clockRead's inverse rounded up, so a timer set for it
// never fires before ns. One 128-bit division. The base for ns before it; UINT64_MAX before a rate or past 2^64.
uint64_t clockCycles(const struct Clock *clock, uint64_t ns);

// From cycles on, the clock counts at hz, carrying on from the time it read there: the first rate sets the time 0 at
// cycles. One writer at a time.
void clockSetRate(struct Clock *clock, uint64_t cycles, uint64_t hz);
