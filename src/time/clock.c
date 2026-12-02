#include "time/clock.h"

#include "lib/wide.h"

// The fields are read and written as relaxed atomics, the sequence orders them: Boehm's seqlock ("Can seqlocks get
// along with programming language memory models?", 2012), plain moves on x86.
static uint64_t load(const uint64_t *field) {
    return __atomic_load_n(field, __ATOMIC_RELAXED);
}

static void store(uint64_t *field, uint64_t value) {
    __atomic_store_n(field, value, __ATOMIC_RELAXED);
}

static uint64_t scale(uint64_t cycles, uint64_t baseCycles, uint64_t baseNs, uint64_t mult) {
    if (cycles < baseCycles) {
        return baseNs;
    }
    return baseNs + (uint64_t)((unsigned __int128)(cycles - baseCycles) * mult >> CLOCK_SHIFT);
}

// The base and multiplier as one consistent set, retried while a new rate is being written.
struct ClockBase {
    uint64_t cycles;
    uint64_t ns;
    uint64_t mult;
};

static struct ClockBase readBase(const struct Clock *clock) {
    for (;;) {
        uint32_t before = __atomic_load_n(&clock->sequence, __ATOMIC_ACQUIRE);
        struct ClockBase base = {
            .cycles = load(&clock->baseCycles),
            .ns = load(&clock->baseNs),
            .mult = load(&clock->mult),
        };
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if ((before & 1) == 0 && __atomic_load_n(&clock->sequence, __ATOMIC_RELAXED) == before) {
            return base;
        }
        __builtin_ia32_pause();
    }
}

uint64_t clockRead(const struct Clock *clock, uint64_t cycles) {
    struct ClockBase base = readBase(clock);
    return scale(cycles, base.cycles, base.ns, base.mult);
}

// The smallest offset whose product reaches (ns - base) << 32: a division rounded up, so clockRead gives ns or later.
uint64_t clockCycles(const struct Clock *clock, uint64_t ns) {
    struct ClockBase base = readBase(clock);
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
    uint32_t sequence = clock->sequence;
    __atomic_store_n(&clock->sequence, sequence + 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    store(&clock->baseCycles, cycles);
    store(&clock->baseNs, now);
    store(&clock->mult, mult);
    store(&clock->hz, hz);
    __atomic_store_n(&clock->sequence, sequence + 2, __ATOMIC_RELEASE);
}
