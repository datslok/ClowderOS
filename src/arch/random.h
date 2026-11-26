// The CPU's random numbers (Intel SDM vol. 1 ch. 7.3.17, AMD APM vol. 3): RDRAND from its generator, RDSEED from its
// noise source. Slow (on Zen 4 65 and about 85000 cycles each, docs/research/RANDOM.md), so they only seed the
// kernel's own generator.
#pragma once

#include <stdint.h>

// Linux's RDRAND_RETRY_LOOPS: a read may fail while the CPU's generator refills. RDSEED fails more often, so it gets
// the same tries; Linux tries it once.
static constexpr unsigned CPU_RANDOM_TRIES = 10;

static inline bool cpuRdrand(uint64_t *value) {
    for (unsigned attempt = 0; attempt < CPU_RANDOM_TRIES; attempt++) {
        bool ok = false;
        __asm__ volatile("rdrand %0" : "=r"(*value), "=@ccc"(ok));
        if (ok) {
            return true;
        }
    }
    return false;
}

static inline bool cpuRdseed(uint64_t *value) {
    for (unsigned attempt = 0; attempt < CPU_RANDOM_TRIES; attempt++) {
        bool ok = false;
        __asm__ volatile("rdseed %0" : "=r"(*value), "=@ccc"(ok));
        if (ok) {
            return true;
        }
    }
    return false;
}

// The cycle counter, mixed into the seed as Linux's random_get_entropy; never read as time (that goes through the
// clock interface, CLAUDE.md rule 8).
static inline uint64_t cpuCycleCounter(void) {
    uint32_t low = 0;
    uint32_t high = 0;
    __asm__ volatile("rdtsc" : "=a"(low), "=d"(high));
    return (uint64_t)high << 32 | low;
}
