#include "lib/random.h"

#include "lib/memory.h"

void randomSeed(struct Random *random, const uint8_t seed[RANDOM_SEED_SIZE]) {
    memcpy(random->key, seed, RANDOM_SEED_SIZE);
    memset(random->output, 0, RANDOM_OUTPUT_SIZE);
    random->used = RANDOM_OUTPUT_SIZE;
}

// Four blocks under the key: the first 32 bytes the next key, the rest to hand out; nothing of them left elsewhere.
static void refill(struct Random *random) {
    static constexpr uint8_t NONCE[CHACHA20_NONCE_SIZE] = {};
    uint8_t blocks[RANDOM_BLOCKS * CHACHA20_BLOCK_SIZE];
    for (unsigned block = 0; block < RANDOM_BLOCKS; block++) {
        chacha20Block(random->key, block, NONCE, blocks + block * CHACHA20_BLOCK_SIZE);
    }
    memcpy(random->key, blocks, CHACHA20_KEY_SIZE);
    memcpy(random->output, blocks + CHACHA20_KEY_SIZE, RANDOM_OUTPUT_SIZE);
    // volatile, so the compiler keeps the zeroing of a buffer it sees no further use of.
    volatile uint8_t *erased = blocks;
    for (size_t index = 0; index < sizeof(blocks); index++) {
        erased[index] = 0;
    }
    random->used = 0;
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
