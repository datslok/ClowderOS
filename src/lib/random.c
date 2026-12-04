#include "lib/random.h"

#include "lib/memory.h"
#include "lib/time_units.h"

static constexpr uint8_t NONCE[CHACHA20_NONCE_SIZE] = {};

void randomErase(void *bytes, size_t count) {
    volatile uint8_t *erased = bytes;
    for (size_t index = 0; index < count; index++) {
        erased[index] = 0;
    }
}

// Nothing to hand out: the next draw refills from the key.
static void dropOutput(struct Random *random) {
    randomErase(random->output, RANDOM_OUTPUT_SIZE);
    random->used = RANDOM_OUTPUT_SIZE;
}

void randomSeed(struct Random *random, const uint8_t seed[RANDOM_SEED_SIZE]) {
    memcpy(random->key, seed, RANDOM_SEED_SIZE);
    dropOutput(random);
    random->generation = RANDOM_NEVER_KEYED;
}

// Four blocks under the key: the first 32 bytes the next key, the rest to hand out; nothing of them left elsewhere.
static void refill(struct Random *random) {
    uint8_t blocks[RANDOM_BLOCKS * CHACHA20_BLOCK_SIZE];
    for (unsigned block = 0; block < RANDOM_BLOCKS; block++) {
        chacha20Block(random->key, block, NONCE, blocks + block * CHACHA20_BLOCK_SIZE);
    }
    memcpy(random->key, blocks, CHACHA20_KEY_SIZE);
    memcpy(random->output, blocks + CHACHA20_KEY_SIZE, RANDOM_OUTPUT_SIZE);
    randomErase(blocks, sizeof(blocks));
    random->used = 0;
}

void randomBaseSeed(struct RandomBase *base, const uint8_t seed[RANDOM_SEED_SIZE]) {
    memcpy(base->key, seed, RANDOM_SEED_SIZE);
    base->generation = RANDOM_NEVER_KEYED + 1;
}

void randomBaseReseed(struct RandomBase *base, const uint64_t fresh[RANDOM_FRESH_WORDS]) {
    uint8_t block[CHACHA20_BLOCK_SIZE];
    chacha20Block(base->key, 0, NONCE, block);
    for (size_t byte = 0; byte < CHACHA20_KEY_SIZE; byte++) {
        base->key[byte] = block[byte] ^ (uint8_t)(fresh[byte / sizeof(uint64_t)] >> (8 * (byte % sizeof(uint64_t))));
    }
    randomErase(block, sizeof(block));
    uint64_t next = base->generation + 1;
    __atomic_store_n(&base->generation, next == RANDOM_NEVER_KEYED ? next + 1 : next, __ATOMIC_RELAXED);
}

void randomRekey(struct Random *random, struct RandomBase *base) {
    uint8_t block[CHACHA20_BLOCK_SIZE];
    chacha20Block(base->key, 0, NONCE, block);
    memcpy(base->key, block, CHACHA20_KEY_SIZE);
    memcpy(random->key, block + CHACHA20_KEY_SIZE, CHACHA20_KEY_SIZE);
    randomErase(block, sizeof(block));
    dropOutput(random);
    random->generation = base->generation;
}

void randomGather(const struct RandomSources *sources, uint64_t words[], size_t count) {
    for (size_t index = 0; index < count; index++) {
        bool read = sources->seed != nullptr && sources->seed(&words[index]);
        read = read || (sources->random != nullptr && sources->random(&words[index]));
        if (!read) {
            words[index] = sources->counter();
        }
    }
}

uint64_t randomReseedIntervalNs(uint64_t uptimeNs) {
    uint64_t uptimeS = uptimeNs / NS_PER_SECOND;
    if (uptimeS >= RANDOM_RESEED_EARLY_S) {
        return RANDOM_RESEED_S * NS_PER_SECOND;
    }
    uint64_t intervalS = uptimeS / 2;
    return (intervalS > RANDOM_RESEED_START_S ? intervalS : RANDOM_RESEED_START_S) * NS_PER_SECOND;
}

void randomBytes(struct Random *random, void *bytes, size_t count) {
    uint8_t *into = bytes;
    while (count > 0) {
        if (random->used == RANDOM_OUTPUT_SIZE) {
            refill(random);
        }
        size_t taken = RANDOM_OUTPUT_SIZE - random->used;
        taken = taken < count ? taken : count;
        memcpy(into, random->output + random->used, taken);
        memset(random->output + random->used, 0, taken);
        random->used += taken;
        into += taken;
        count -= taken;
    }
}

uint32_t randomU32(struct Random *random) {
    uint32_t value = 0;
    randomBytes(random, &value, sizeof(value));
    return value;
}

uint64_t randomU64(struct Random *random) {
    uint64_t value = 0;
    randomBytes(random, &value, sizeof(value));
    return value;
}

// sample × bound's top half is the value; a low half below 2^32 mod bound falls in the part that would make some
// values likelier, so the sample is drawn again (Lemire, as Linux). Rare: at most bound / 2^32 of samples.
uint32_t randomBelow(struct Random *random, uint32_t bound) {
    if (bound == 0) {
        return 0;
    }
    uint64_t product = (uint64_t)randomU32(random) * bound;
    if ((uint32_t)product < bound) {
        uint32_t threshold = -bound % bound;
        while ((uint32_t)product < threshold) {
            product = (uint64_t)randomU32(random) * bound;
        }
    }
    return (uint32_t)(product >> 32);
}

bool randomSamplesVary(const uint64_t samples[RANDOM_CHECK_SAMPLES]) {
    unsigned changes = 0;
    for (unsigned index = 1; index < RANDOM_CHECK_SAMPLES; index++) {
        changes += samples[index] != samples[index - 1];
    }
    return changes >= RANDOM_CHECK_CHANGES;
}
