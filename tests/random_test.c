#include "lib/chacha20.h"
#include "lib/random.h"
#include "lib/time_units.h"
#include "test.h"

#include <string.h>

// RFC 8439's appendix A.1, test vector 1: the zero key's block 0.
static void zeroKeyBlock(unsigned counter, uint8_t block[CHACHA20_BLOCK_SIZE]) {
    const uint8_t key[CHACHA20_KEY_SIZE] = {};
    const uint8_t nonce[CHACHA20_NONCE_SIZE] = {};
    chacha20Block(key, counter, nonce, block);
}

static void seedZero(struct Random *random) {
    const uint8_t seed[RANDOM_SEED_SIZE] = {};
    randomSeed(random, seed);
}

// A refill runs blocks 0 to 3 under the key: block 0's first 32 bytes become the next key (fast key erasure), the rest
// is handed out in order. The zero key's block 0 holds 7c5941da at byte 32 (RFC 8439, A.1).
TEST(randomHandsOutTheBlocksAfterTheNextKey) {
    struct Random random;
    seedZero(&random);
    CHECK_EQUAL(randomU32(&random), 0x7c5941dau);
    uint8_t expected[RANDOM_BLOCKS * CHACHA20_BLOCK_SIZE];
    for (unsigned block = 0; block < RANDOM_BLOCKS; block++) {
        zeroKeyBlock(block, expected + block * CHACHA20_BLOCK_SIZE);
    }
    uint8_t rest[RANDOM_OUTPUT_SIZE - 4];
    randomBytes(&random, rest, sizeof(rest));
    CHECK_EQUAL(memcmp(rest, expected + CHACHA20_KEY_SIZE + 4, sizeof(rest)), 0);
}

// Past a refill's output, the next uses the key the last one made, and the old key is gone.
TEST(theNextRefillUsesTheNewKey) {
    struct Random random;
    seedZero(&random);
    uint8_t first[RANDOM_OUTPUT_SIZE];
    randomBytes(&random, first, sizeof(first));
    uint8_t zeroBlock[CHACHA20_BLOCK_SIZE];
    zeroKeyBlock(0, zeroBlock);
    CHECK_EQUAL(memcmp(random.key, zeroBlock, CHACHA20_KEY_SIZE), 0);
    uint8_t expected[CHACHA20_BLOCK_SIZE];
    const uint8_t nonce[CHACHA20_NONCE_SIZE] = {};
    chacha20Block(zeroBlock, 0, nonce, expected);
    uint8_t next[CHACHA20_BLOCK_SIZE - CHACHA20_KEY_SIZE];
    randomBytes(&random, next, sizeof(next));
    CHECK_EQUAL(memcmp(next, expected + CHACHA20_KEY_SIZE, sizeof(next)), 0);
}

// What was handed out is zeroed in the generator, as Linux's batches, so a later look at its memory finds none of it.
TEST(handedOutBytesAreErased) {
    struct Random random;
    seedZero(&random);
    randomU64(&random);
    randomU32(&random);
    for (unsigned index = 0; index < 12; index++) {
        CHECK_EQUAL(random.output[index], 0);
    }
    CHECK(random.output[12] != 0 || random.output[13] != 0);
}

TEST(differentSeedsGiveDifferentNumbers) {
    struct Random first;
    struct Random second;
    seedZero(&first);
    uint8_t seed[RANDOM_SEED_SIZE] = {};
    seed[0] = 1;
    randomSeed(&second, seed);
    CHECK(randomU64(&first) != randomU64(&second));
}

// Linux's get_random_u32_below: below the bound, every value reached; 0 for a bound of 0 or 1.
TEST(randomBelowStaysBelowTheBound) {
    struct Random random;
    seedZero(&random);
    unsigned seen[7] = {};
    for (unsigned draw = 0; draw < 7000; draw++) {
        uint32_t value = randomBelow(&random, 7);
        REQUIRE(value < 7);
        seen[value]++;
    }
    for (unsigned value = 0; value < 7; value++) {
        CHECK(seen[value] > 800 && seen[value] < 1200);
    }
    CHECK_EQUAL(randomBelow(&random, 1), 0u);
    CHECK_EQUAL(randomBelow(&random, 0), 0u);
}

// Lemire's method: a sample whose low half of sample × bound falls below 2^32 mod bound is drawn again, so no value
// is likelier than another. Found here a bound that rejects the zero seed's first sample and keeps its second.
TEST(randomBelowDrawsAgainOnARejectedSample) {
    const uint64_t first = 0x7c5941da;
    const uint64_t second = 0x8d485751;
    uint32_t bound = 0x80000000;
    for (; bound < 0xffffffff; bound++) {
        uint32_t threshold = (uint32_t)-bound % bound;
        if ((uint32_t)(first * bound) < threshold && (uint32_t)(second * bound) >= threshold) {
            break;
        }
    }
    REQUIRE(bound < 0xffffffff);
    struct Random random;
    seedZero(&random);
    CHECK_EQUAL(randomBelow(&random, bound), (uint32_t)(second * bound >> 32));
}

// Linux's x86_init_rdrand: 8 samples, at least 5 of the 7 steps between them changing the value.
TEST(stuckSamplesAreCaught) {
    const uint64_t varied[RANDOM_CHECK_SAMPLES] = {1, 2, 3, 4, 5, 6, 7, 8};
    const uint64_t stuck[RANDOM_CHECK_SAMPLES] = {5, 5, 5, 5, 5, 5, 5, 5};
    const uint64_t fiveChanges[RANDOM_CHECK_SAMPLES] = {1, 2, 3, 4, 5, 6, 6, 6};
    const uint64_t fourChanges[RANDOM_CHECK_SAMPLES] = {1, 2, 3, 4, 5, 5, 5, 5};
    CHECK(randomSamplesVary(varied));
    CHECK(!randomSamplesVary(stuck));
    CHECK(randomSamplesVary(fiveChanges));
    CHECK(!randomSamplesVary(fourChanges));
}

// Linux's crng_reseed_interval: half the uptime in whole seconds, at least 1 s, until 120 s; then 60 s.
TEST(reseedsFollowLinuxsSchedule) {
    CHECK_EQUAL(randomReseedIntervalNs(0), NS_PER_SECOND);
    CHECK_EQUAL(randomReseedIntervalNs(3 * NS_PER_SECOND + 900'000'000), NS_PER_SECOND);
    CHECK_EQUAL(randomReseedIntervalNs(4 * NS_PER_SECOND), 2 * NS_PER_SECOND);
    CHECK_EQUAL(randomReseedIntervalNs(5 * NS_PER_SECOND + 500'000'000), 2 * NS_PER_SECOND);
    CHECK_EQUAL(randomReseedIntervalNs(119 * NS_PER_SECOND + 999'999'999), 59 * NS_PER_SECOND);
    CHECK_EQUAL(randomReseedIntervalNs(120 * NS_PER_SECOND), 60 * NS_PER_SECOND);
    CHECK_EQUAL(randomReseedIntervalNs(100'000 * NS_PER_SECOND), 60 * NS_PER_SECOND);
}

static void seedBaseZero(struct RandomBase *base) {
    const uint8_t seed[RANDOM_SEED_SIZE] = {};
    randomBaseSeed(base, seed);
}

// A core's generator starts zeroed, never keyed, so its first use rekeys it from the base.
TEST(aNewGeneratorIsBehindTheBase) {
    struct RandomBase base;
    seedBaseZero(&base);
    struct Random random = {};
    CHECK(randomBehind(&random, &base));
    randomRekey(&random, &base);
    CHECK(!randomBehind(&random, &base));
}

// Linux's crng_fast_key_erasure from base_crng: one block under the base's key, its first 32 bytes the base's next
// key, the next 32 the generator's key; the generator's old output dropped, so its next draw comes from the new key.
TEST(aRekeyTakesTheBasesBlockAfterItsNextKey) {
    struct RandomBase base;
    seedBaseZero(&base);
    struct Random random;
    seedZero(&random);
    (void)randomU32(&random);
    randomRekey(&random, &base);
    uint8_t block[CHACHA20_BLOCK_SIZE];
    zeroKeyBlock(0, block);
    CHECK_EQUAL(memcmp(base.key, block, CHACHA20_KEY_SIZE), 0);
    CHECK_EQUAL(memcmp(random.key, block + CHACHA20_KEY_SIZE, CHACHA20_KEY_SIZE), 0);
    uint8_t refill[CHACHA20_BLOCK_SIZE];
    const uint8_t nonce[CHACHA20_NONCE_SIZE] = {};
    chacha20Block(random.key, 0, nonce, refill);
    uint32_t expected = 0;
    memcpy(&expected, refill + CHACHA20_KEY_SIZE, sizeof(expected));
    CHECK_EQUAL(randomU32(&random), expected);
}

// The base's next key is a block under its old one XORed with the fresh words, so it is as hard to guess as the
// harder of the two; the generation moves on, so every core rekeys on its next use.
TEST(aReseedMixesFreshWordsIntoTheNextKey) {
    struct RandomBase base;
    seedBaseZero(&base);
    uint64_t generation = base.generation;
    const uint64_t fresh[RANDOM_FRESH_WORDS] = {0x0123456789abcdef, 0xfedcba9876543210, 0x1111111111111111, 42};
    randomBaseReseed(&base, fresh);
    uint8_t expected[CHACHA20_BLOCK_SIZE];
    zeroKeyBlock(0, expected);
    for (unsigned word = 0; word < RANDOM_FRESH_WORDS; word++) {
        for (unsigned byte = 0; byte < sizeof(uint64_t); byte++) {
            expected[word * sizeof(uint64_t) + byte] ^= (uint8_t)(fresh[word] >> (8 * byte));
        }
    }
    CHECK_EQUAL(memcmp(base.key, expected, CHACHA20_KEY_SIZE), 0);
    CHECK_EQUAL(base.generation, generation + 1);
    struct Random random = {};
    randomRekey(&random, &base);
    randomBaseReseed(&base, fresh);
    CHECK(randomBehind(&random, &base));
}

// As Linux's next_gen, the generation skips the value a new generator holds, so none is ever taken as keyed.
TEST(theGenerationSkipsNeverKeyed) {
    struct RandomBase base;
    seedBaseZero(&base);
    CHECK(base.generation != RANDOM_NEVER_KEYED);
    base.generation = UINT64_MAX;
    const uint64_t fresh[RANDOM_FRESH_WORDS] = {};
    randomBaseReseed(&base, fresh);
    CHECK(base.generation != RANDOM_NEVER_KEYED);
}

// Sources for randomGather: each fails while its failures last, and counts its reads.
static unsigned seedFailures;
static unsigned randomFailures;
static uint64_t seedReads;
static uint64_t randomReads;
static uint64_t counterReads;

static bool fakeSeed(uint64_t *value) {
    seedReads++;
    if (seedFailures > 0) {
        seedFailures--;
        return false;
    }
    *value = 0x5eed0000 + seedReads;
    return true;
}

static bool fakeRandom(uint64_t *value) {
    randomReads++;
    if (randomFailures > 0) {
        randomFailures--;
        return false;
    }
    *value = 0xa4d0000 + randomReads;
    return true;
}

static uint64_t fakeCounter(void) {
    return 0xc0c00000 + ++counterReads;
}

static void resetSources(unsigned seedFails, unsigned randomFails) {
    seedFailures = seedFails;
    randomFailures = randomFails;
    seedReads = randomReads = counterReads = 0;
}

// Linux's extract_entropy: each word from RDSEED, else RDRAND, else the cycle counter.
TEST(gatheringFallsBackWordByWord) {
    const struct RandomSources both = {.seed = fakeSeed, .random = fakeRandom, .counter = fakeCounter};
    uint64_t words[3];
    resetSources(0, 0);
    randomGather(&both, words, 3);
    CHECK_EQUAL(words[0], 0x5eed0001u);
    CHECK_EQUAL(words[2], 0x5eed0003u);
    CHECK_EQUAL(randomReads, 0u);
    resetSources(1, 0);
    randomGather(&both, words, 2);
    CHECK_EQUAL(words[0], 0xa4d0001u);
    CHECK_EQUAL(words[1], 0x5eed0002u);
    resetSources(1, 1);
    randomGather(&both, words, 2);
    CHECK_EQUAL(words[0], 0xc0c00001u);
    CHECK_EQUAL(words[1], 0x5eed0002u);
}

// A source the boot's check refused is left out: nullptr.
TEST(gatheringSkipsAbsentSources) {
    const struct RandomSources onlyRandom = {.random = fakeRandom, .counter = fakeCounter};
    const struct RandomSources none = {.counter = fakeCounter};
    uint64_t word = 0;
    resetSources(0, 0);
    randomGather(&onlyRandom, &word, 1);
    CHECK_EQUAL(word, 0xa4d0001u);
    randomGather(&none, &word, 1);
    CHECK_EQUAL(word, 0xc0c00001u);
}
