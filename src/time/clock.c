#include "time/clock.h"

#include "lib/wide.h"

static void store(uint64_t *field, uint64_t value) {
    __atomic_store_n(field, value, __ATOMIC_RELAXED);
}

static void writeCopy(struct ClockBase *copy, const struct ClockBase *base) {
    store(&copy->cycles, base->cycles);
    store(&copy->ns, base->ns);
    store(&copy->mult, base->mult);
}

// One step of the latch: the sequence moved on, so readers leave this copy, then the copy written.
static void writeStep(struct Clock *clock, struct ClockBase *copy, const struct ClockBase *base) {
    __atomic_store_n(&clock->sequence, clock->sequence + 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    writeCopy(copy, base);
}

// The smallest offset whose product reaches (ns - base) << 32: a division rounded up, so clockRead gives ns or later.
uint64_t clockCycles(const struct Clock *clock, uint64_t ns) {
    struct ClockBase base = clockReadBase(clock);
    if (base.mult == 0) {
        return UINT64_MAX;
    }
    if (ns <= base.ns) {
        return base.cycles;
    }
    unsigned __int128 scaled = (unsigned __int128)(ns - base.ns) << CLOCK_SHIFT;
    uint64_t offset = wideDivide(scaled + base.mult - 1, base.mult);
    return offset > UINT64_MAX - base.cycles ? UINT64_MAX : base.cycles + offset;
}

void clockSetRate(struct Clock *clock, uint64_t cycles, uint64_t hz) {
    uint64_t now = clockRead(clock, cycles);
    uint64_t mult = hz == 0 ? 0 : wideDivide(((unsigned __int128)NS_PER_SECOND << CLOCK_SHIFT) + hz / 2, hz);
    struct ClockBase base = {.cycles = cycles, .ns = now, .mult = mult};
    writeStep(clock, &clock->copies[0], &base);
    writeStep(clock, &clock->copies[1], &base);
    store(&clock->hz, hz);
    __atomic_thread_fence(__ATOMIC_RELEASE);
}
