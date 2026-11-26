#include "lib/chacha20.h"
#include "lib/random.h"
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
