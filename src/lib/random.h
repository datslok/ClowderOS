// A random generator on ChaCha20 (lib/chacha20.h), as Linux's per-core one (docs/research/RANDOM.md): seeded once with
// 32 bytes, it runs four blocks at a time under its key, keeps the first 32 bytes as its next key and hands out the
// rest. Fast key erasure (Bernstein): the old key is gone at once, so a later look at the generator cannot recover
// anything it handed out before; each byte handed out is zeroed too. One per core, so no lock; seeded from the
// hardware by the kernel's random/.
#pragma once

#include "lib/chacha20.h"

#include <stddef.h>
#include <stdint.h>

static constexpr size_t RANDOM_SEED_SIZE = CHACHA20_KEY_SIZE;
// Blocks a refill runs: 224 bytes out for 256 made, so the key costs an eighth.
static constexpr unsigned RANDOM_BLOCKS = 4;
static constexpr size_t RANDOM_OUTPUT_SIZE = RANDOM_BLOCKS * CHACHA20_BLOCK_SIZE - CHACHA20_KEY_SIZE;

struct Random {
    uint8_t key[CHACHA20_KEY_SIZE];
    uint8_t output[RANDOM_OUTPUT_SIZE];
    // Bytes of output handed out; the rest is still to come.
    size_t used;
};

// The seed as key, nothing to hand out yet.
void randomSeed(struct Random *random, const uint8_t seed[RANDOM_SEED_SIZE]);

void randomBytes(struct Random *random, void *bytes, size_t count);
uint32_t randomU32(struct Random *random);
uint64_t randomU64(struct Random *random);

// Uniform in [0, bound), as Linux's get_random_u32_below: Lemire's method, with no bias. 0 for a bound of 0.
uint32_t randomBelow(struct Random *random, uint32_t bound);

// Linux's check of RDRAND at boot (x86_init_rdrand): of 8 samples in a row, at least 5 of the 7 steps change the value.
static constexpr unsigned RANDOM_CHECK_SAMPLES = 8;
static constexpr unsigned RANDOM_CHECK_CHANGES = 5;
bool randomSamplesVary(const uint64_t samples[RANDOM_CHECK_SAMPLES]);
