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
    // The base's generation its key came from (randomRekey); RANDOM_NEVER_KEYED when it never took one.
    uint64_t generation;
};

// Zeroes bytes even when the compiler sees no later read of them, as Linux's memzero_explicit: for keys and seeds.
void randomErase(void *bytes, size_t count);

// The seed as key, nothing to hand out yet.
void randomSeed(struct Random *random, const uint8_t seed[RANDOM_SEED_SIZE]);

void randomBytes(struct Random *random, void *bytes, size_t count);
uint32_t randomU32(struct Random *random);
uint64_t randomU64(struct Random *random);

// Uniform in [0, bound), as Linux's get_random_u32_below: Lemire's method, with no bias. 0 for a bound of 0.
uint32_t randomBelow(struct Random *random, uint32_t bound);

// The base generator, Linux's base_crng: one for the machine, reseeded from the hardware on Linux's schedule. Each
// core's generator takes a new key from it on its next use once the generation has moved on, so an idle core does
// nothing. Its user holds a lock around it.
struct RandomBase {
    uint8_t key[CHACHA20_KEY_SIZE];
    uint64_t generation;
};

// A zeroed generator's generation, which the base never holds: as Linux's per-core ULONG_MAX, it rekeys on first use.
static constexpr uint64_t RANDOM_NEVER_KEYED = 0;
// The hardware's words a reseed mixes in: one key's worth.
static constexpr size_t RANDOM_FRESH_WORDS = CHACHA20_KEY_SIZE / sizeof(uint64_t);
// Linux's CRNG_RESEED_START_INTERVAL and CRNG_RESEED_INTERVAL, and the uptime from which the second holds.
static constexpr uint64_t RANDOM_RESEED_START_S = 1;
static constexpr uint64_t RANDOM_RESEED_S = 60;
static constexpr uint64_t RANDOM_RESEED_EARLY_S = 2 * RANDOM_RESEED_S;

// The seed as key, the first generation.
void randomBaseSeed(struct RandomBase *base, const uint8_t seed[RANDOM_SEED_SIZE]);

// The base's next key is a ChaCha20 block under its old one XORed with fresh, so it is as hard to guess as the harder
// of the two (Linux hashes its input pool with the fresh words by BLAKE2s: ROADMAP.md, phase 6); the old key is erased
// and the generation moves on.
void randomBaseReseed(struct RandomBase *base, const uint64_t fresh[RANDOM_FRESH_WORDS]);

// Whether random's key is from an older generation than the base's. Read without the lock, as Linux's READ_ONCE.
static inline bool randomBehind(const struct Random *random, const struct RandomBase *base) {
    return random->generation != __atomic_load_n(&base->generation, __ATOMIC_RELAXED);
}

// Linux's crng_fast_key_erasure from base_crng: a block under the base's key, its first 32 bytes the base's next key,
// the next 32 random's key; random's output still to come dropped and zeroed.
void randomRekey(struct Random *random, struct RandomBase *base);

// The hardware's random numbers: seed (RDSEED) and random (RDRAND) each nullptr when the boot's check refused it.
struct RandomSources {
    bool (*seed)(uint64_t *value);
    bool (*random)(uint64_t *value);
    uint64_t (*counter)(void);
};

// Linux's extract_entropy: each word from seed, else random, else the cycle counter.
void randomGather(const struct RandomSources *sources, uint64_t words[], size_t count);

// Linux's crng_reseed_interval: until 120 s of uptime half of it in whole seconds, at least 1 s, so early secrets soon
// get fresh keys; then 60 s.
uint64_t randomReseedIntervalNs(uint64_t uptimeNs);

// Linux's check of RDRAND at boot (x86_init_rdrand): of 8 samples in a row, at least 5 of the 7 steps change the value.
static constexpr unsigned RANDOM_CHECK_SAMPLES = 8;
static constexpr unsigned RANDOM_CHECK_CHANGES = 5;
bool randomSamplesVary(const uint64_t samples[RANDOM_CHECK_SAMPLES]);
