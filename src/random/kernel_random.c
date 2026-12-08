#include "random/kernel_random.h"

#include "arch/cpu.h"
#include "arch/per_core.h"
#include "arch/random.h"
#include "arch/sections.h"
#include "arch/spinlock.h"
#define LOG_PREFIX "random: "
#include "log/log.h"
#include "log/panic.h"

static constexpr unsigned SEED_WORDS = RANDOM_SEED_SIZE / sizeof(uint64_t);

// The base, Linux's base_crng, and its lock, Linux's base_crng.lock: taken by a reseed and by each core's rekey.
static struct RandomBase base;
static struct SpinLock baseLock;
// The sources that passed the boot's check, for every reseed.
static struct RandomSources sources = {.counter = cpuCycleCounter};

// Where programs read the generation, nullptr without a vDSO.
RO_AFTER_INIT static uint64_t *shownGeneration;

// Each core's generator: zeroed, so never keyed, and keyed from the base on its first use, as Linux's crngs.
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
    sources.seed = fromRdseed ? cpuRdseed : nullptr;
    sources.random = fromRdrand ? cpuRdrand : nullptr;
    seed[0] ^= cpuCycleCounter();
    randomBaseSeed(&base, (const uint8_t *)seed);
    randomErase(seed, sizeof(seed));
    const char *names = fromRdseed && fromRdrand ? "RDSEED and RDRAND" : fromRdseed ? "RDSEED" : "RDRAND";
    logInfo("ChaCha20 generator seeded from %s; reseeded each minute, each core rekeyed on its next use", names);
}

struct Random *kernelRandom(void) {
    struct Random *random = THIS_CORE_POINTER(generator);
    if (randomBehind(random, &base)) {
        uint64_t flags = spinLockIrqSave(&baseLock);
        randomRekey(random, &base);
        spinUnlockIrqRestore(&baseLock, flags);
    }
    return random;
}

// Under the lock, or two reseeds could show their generations in the wrong order.
static void showGeneration(void) {
    if (shownGeneration != nullptr) {
        __atomic_store_n(shownGeneration, base.generation, __ATOMIC_RELEASE);
    }
}

void kernelRandomShowGeneration(uint64_t *shown) {
    uint64_t flags = spinLockIrqSave(&baseLock);
    shownGeneration = shown;
    showGeneration();
    spinUnlockIrqRestore(&baseLock, flags);
}

// The hardware read outside the lock: RDSEED is slow, and no core waits on it.
void kernelRandomReseed(void) {
    uint64_t fresh[RANDOM_FRESH_WORDS];
    randomGather(&sources, fresh, RANDOM_FRESH_WORDS);
    uint64_t flags = spinLockIrqSave(&baseLock);
    randomBaseReseed(&base, fresh);
    showGeneration();
    spinUnlockIrqRestore(&baseLock, flags);
    randomErase(fresh, sizeof(fresh));
}

uint64_t kernelRandomGeneration(void) {
    return __atomic_load_n(&base.generation, __ATOMIC_RELAXED);
}
