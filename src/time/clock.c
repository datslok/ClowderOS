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

uint64_t clockRead(const struct Clock *clock, uint64_t cycles) {
    for (;;) {
        uint32_t before = __atomic_load_n(&clock->sequence, __ATOMIC_ACQUIRE);
        uint64_t baseCycles = load(&clock->baseCycles);
        uint64_t baseNs = load(&clock->baseNs);
        uint64_t mult = load(&clock->mult);
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if ((before & 1) == 0 && __atomic_load_n(&clock->sequence, __ATOMIC_RELAXED) == before) {
            return scale(cycles, baseCycles, baseNs, mult);
        }
        __builtin_ia32_pause();
    }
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
