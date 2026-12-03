#include "time/counter.h"

#include "lib/wide.h"

static constexpr uint64_t NS_PER_SECOND = 1'000'000'000;

// last is loaded before the counter is read, so the value is never older than it: a value from before last would
// read as almost a whole wrap ahead. x86 keeps loads in order (an uncached load or a port read too), and the acquire
// keeps the compiler from moving the read above it. last is not loaded again: another core may have moved it past
// this value meanwhile.
uint64_t counterRead(struct CounterStretch *stretch, const struct ClockCounter *counter) {
    uint64_t last = __atomic_load_n(&stretch->last, __ATOMIC_ACQUIRE);
    uint64_t moved = (counter->read(counter->context) - last) & counter->mask;
    uint64_t stretched = last + moved;
    // A quarter wrap behind: moved forward, so readers write it rarely and an idle machine needs only the timer's read.
    if (moved > counter->mask >> 2) {
        __atomic_compare_exchange_n(&stretch->last, &last, stretched, false, __ATOMIC_RELEASE, __ATOMIC_RELAXED);
    }
    return stretched;
}

uint64_t counterHalfWrap_ns(const struct ClockCounter *counter) {
    if (counter->mask == UINT64_MAX) {
        return 0;
    }
    return wideDivide((unsigned __int128)(counter->mask / 2 + 1) * NS_PER_SECOND, counter->hz);
}
