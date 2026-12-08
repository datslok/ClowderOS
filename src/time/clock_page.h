// The kernel's clock on a page of its own, which every program may read (docs/architecture/vdso.md): nothing goes here
// that a program may not know. Written only when the rate or the date changes, by time/kernel_clock.c and
// time/kernel_real_time.c; and at each reseed, by random/kernel_random.c.
#pragma once

#include "arch/page.h"
#include "time/clock.h"

#include <stdint.h>

// Aligned to a page, so it fills one and shares it with nothing.
struct ClockPage {
    alignas(PAGE_SIZE) struct Clock clock;
    // The date when the clock read 0. One word, so a reader never sees half of a change.
    uint64_t realTimeAtZero;
    // The clock counts the TSC, which a program can read itself. Set once, before any program runs.
    bool onTsc;
    // The random base's generation (kernelRandomShowGeneration): the vDSO's getrandom takes a new key when it moves.
    uint64_t randomGeneration;
};
static_assert(sizeof(struct ClockPage) == PAGE_SIZE);

extern struct ClockPage kernelClockPage;

// The date, ns from 1970, when the clock reads sinceBoot.
static inline uint64_t clockPageDate(const struct ClockPage *page, uint64_t sinceBoot) {
    return __atomic_load_n(&page->realTimeAtZero, __ATOMIC_RELAXED) + sinceBoot;
}
