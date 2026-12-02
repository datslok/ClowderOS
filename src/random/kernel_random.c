#include "random/kernel_random.h"

#include "arch/cpu.h"
#include "arch/per_core.h"
#include "arch/random.h"
#define LOG_PREFIX "random: "
#include "log/log.h"
#include "log/panic.h"

static constexpr unsigned SEED_WORDS = RANDOM_SEED_SIZE / sizeof(uint64_t);

// Each core's generator.
PER_CORE static struct Random generator;

// A source's samples XORed into the seed when the CPU has it and they pass Linux's check; whether they did.
static bool mixSource(const char *name, struct CpuFeature feature, bool (*read)(uint64_t *), uint64_t seed[]) {
    if (!cpuHas(feature)) {
        return false;
    }
    uint64_t samples[RANDOM_CHECK_SAMPLES];
    for (unsigned index = 0; index < RANDOM_CHECK_SAMPLES; index++) {
        if (!read(&samples[index])) {
            logWarning("%s failed %u times in a row; not used", name, CPU_RANDOM_TRIES);
            return false;
        }
    }
    if (!randomSamplesVary(samples)) {
        logWarning("%s is not reliable on this CPU; not used", name);
        return false;
    }
    for (unsigned index = 0; index < RANDOM_CHECK_SAMPLES; index++) {
        seed[index % SEED_WORDS] ^= samples[index];
    }
    return true;
}

void kernelRandomStart(void) {
    uint64_t seed[SEED_WORDS] = {};
    bool fromRdseed = mixSource("RDSEED", CPU_RDSEED, cpuRdseed, seed);
    bool fromRdrand = mixSource("RDRAND", CPU_RDRAND, cpuRdrand, seed);
    if (!fromRdseed && !fromRdrand) {
        panic("no random source: the CPU has no working RDSEED or RDRAND");
    }
    seed[0] ^= cpuCycleCounter();
    randomSeed(THIS_CORE_POINTER(generator), (const uint8_t *)seed);
    // volatile, so the compiler keeps the zeroing of a seed it sees no further use of.
    volatile uint64_t *erased = seed;
    for (unsigned index = 0; index < SEED_WORDS; index++) {
        erased[index] = 0;
    }
    const char *sources = fromRdseed && fromRdrand ? "RDSEED and RDRAND" : fromRdseed ? "RDSEED" : "RDRAND";
    if (thisCoreNumber() == 0) {
        logInfo("ChaCha20 generator seeded from %s", sources);
    }
}

struct Random *kernelRandom(void) {
    return THIS_CORE_POINTER(generator);
}
