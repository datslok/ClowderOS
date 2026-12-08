// The clock's arithmetic: a cycle count to nanoseconds by one multiply, ns = baseNs + ((cycles - baseCycles) × mult)
// >> 32 with a 128-bit product, mult = 2^32 × 10^9 / hz rounded (docs/research/TIME.md). No overflow for 2^64 ns (584
// years), so nothing ever rebases it and no tick keeps it. Pure: the cycles are the caller's, so tests feed their own.
#pragma once

#include "lib/time_units.h"

#include <stdint.h>

// Where the time counts from, and how fast.
struct ClockBase {
    uint64_t cycles;
    uint64_t ns;
    uint64_t mult;
};

// Linux's cyc2ns latch: two copies of the base behind a sequence counter. A new rate goes into the first copy while
// the sequence is odd, then into the second while it is even, and a reader takes the copy the sequence's low bit
// names. So a reader never mixes an old base with a new multiplier, and never waits for the writer: an NMI or a
// machine check on the writer's own core reads the copy not being written, where a seqlock would spin forever.
struct Clock {
    uint32_t sequence;
    struct ClockBase copies[2];
    uint64_t hz;
};

static constexpr unsigned CLOCK_SHIFT = 32;

// The copy the sequence names, retried only when the sequence moved while it was read: a writer on another core
// finished a step meanwhile. One on this core cannot, as it waits for the reader to return. The fields are relaxed
// atomics, the sequence orders them: Boehm's seqlock ("Can seqlocks get along with programming language memory
// models?", 2012), plain moves on x86.
static inline struct ClockBase clockReadBase(const struct Clock *clock) {
    for (;;) {
        uint32_t before = __atomic_load_n(&clock->sequence, __ATOMIC_ACQUIRE);
        const struct ClockBase *copy = &clock->copies[before & 1];
        struct ClockBase base = {
            .cycles = __atomic_load_n(&copy->cycles, __ATOMIC_RELAXED),
            .ns = __atomic_load_n(&copy->ns, __ATOMIC_RELAXED),
            .mult = __atomic_load_n(&copy->mult, __ATOMIC_RELAXED),
        };
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (__atomic_load_n(&clock->sequence, __ATOMIC_RELAXED) == before) {
            return base;
        }
        __builtin_ia32_pause();
    }
}

// How long cycles last at the base's rate.
static inline uint64_t clockSpan(const struct ClockBase *base, uint64_t cycles) {
    return (uint64_t)((unsigned __int128)cycles * base->mult >> CLOCK_SHIFT);
}

// The time at cycles; 0 before a rate is set, and the base for cycles before it. Inline, as programs read the clock by
// it too (vdso/clock.c).
static inline uint64_t clockRead(const struct Clock *clock, uint64_t cycles) {
    struct ClockBase base = clockReadBase(clock);
    if (cycles < base.cycles) {
        return base.ns;
    }
    return base.ns + clockSpan(&base, cycles - base.cycles);
}

// The first cycle count at which the clock reads ns or later: clockRead's inverse rounded up, so a timer set for it
// never fires before ns. One 128-bit division. The base for ns before it; UINT64_MAX before a rate or past 2^64.
uint64_t clockCycles(const struct Clock *clock, uint64_t ns);

// From cycles on, the clock counts at hz, carrying on from the time it read there: the first rate sets the time 0 at
// cycles. One writer at a time.
void clockSetRate(struct Clock *clock, uint64_t cycles, uint64_t hz);
