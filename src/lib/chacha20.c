#include "lib/chacha20.h"

// "expand 32-byte k", the RFC's constants.
static constexpr uint32_t CONSTANTS[4] = {0x61707865, 0x3320646e, 0x79622d32, 0x6b206574};
static constexpr unsigned DOUBLE_ROUNDS = 10;

static uint32_t loadLittle(const uint8_t *bytes) {
    return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

static void storeLittle(uint8_t *bytes, uint32_t word) {
    bytes[0] = (uint8_t)word;
    bytes[1] = (uint8_t)(word >> 8);
    bytes[2] = (uint8_t)(word >> 16);
    bytes[3] = (uint8_t)(word >> 24);
}

static uint32_t rotate(uint32_t word, unsigned bits) {
    return word << bits | word >> (32 - bits);
}

// The RFC's quarter round, section 2.1.
static void quarterRound(uint32_t state[16], unsigned a, unsigned b, unsigned c, unsigned d) {
    state[a] += state[b];
    state[d] = rotate(state[d] ^ state[a], 16);
    state[c] += state[d];
    state[b] = rotate(state[b] ^ state[c], 12);
    state[a] += state[b];
    state[d] = rotate(state[d] ^ state[a], 8);
    state[c] += state[d];
    state[b] = rotate(state[b] ^ state[c], 7);
}

void chacha20Block(const uint8_t key[CHACHA20_KEY_SIZE], uint32_t counter, const uint8_t nonce[CHACHA20_NONCE_SIZE],
                   uint8_t block[CHACHA20_BLOCK_SIZE]) {
    uint32_t initial[16];
    for (unsigned index = 0; index < 4; index++) {
        initial[index] = CONSTANTS[index];
    }
    for (unsigned index = 0; index < 8; index++) {
        initial[4 + index] = loadLittle(key + index * 4);
    }
    initial[12] = counter;
    for (unsigned index = 0; index < 3; index++) {
        initial[13 + index] = loadLittle(nonce + index * 4);
    }
    uint32_t state[16];
    for (unsigned index = 0; index < 16; index++) {
        state[index] = initial[index];
    }
    for (unsigned round = 0; round < DOUBLE_ROUNDS; round++) {
        quarterRound(state, 0, 4, 8, 12);
        quarterRound(state, 1, 5, 9, 13);
        quarterRound(state, 2, 6, 10, 14);
        quarterRound(state, 3, 7, 11, 15);
        quarterRound(state, 0, 5, 10, 15);
        quarterRound(state, 1, 6, 11, 12);
        quarterRound(state, 2, 7, 8, 13);
        quarterRound(state, 3, 4, 9, 14);
    }
    for (unsigned index = 0; index < 16; index++) {
        storeLittle(block + index * 4, state[index] + initial[index]);
    }
}
