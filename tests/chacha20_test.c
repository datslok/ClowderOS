#include "lib/chacha20.h"
#include "test.h"

#include <string.h>

// A key of bytes 0, 1, 2 and so on, as RFC 8439's section 2.3.2.
static void countingKey(uint8_t key[CHACHA20_KEY_SIZE]) {
    for (unsigned index = 0; index < CHACHA20_KEY_SIZE; index++) {
        key[index] = (uint8_t)index;
    }
}

// The block's 16 words, little-endian, as the RFC prints its states.
static uint32_t wordOf(const uint8_t block[CHACHA20_BLOCK_SIZE], unsigned index) {
    const uint8_t *bytes = block + index * 4;
    return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

// RFC 8439, section 2.3.2: the serialized block.
TEST(chacha20MatchesRfc8439sBlockVector) {
    uint8_t key[CHACHA20_KEY_SIZE];
    countingKey(key);
    const uint8_t nonce[CHACHA20_NONCE_SIZE] = {0, 0, 0, 0x09, 0, 0, 0, 0x4a, 0, 0, 0, 0};
    static constexpr uint8_t expected[CHACHA20_BLOCK_SIZE] = {
        0x10, 0xf1, 0xe7, 0xe4, 0xd1, 0x3b, 0x59, 0x15, 0x50, 0x0f, 0xdd, 0x1f, 0xa3, 0x20, 0x71, 0xc4,
        0xc7, 0xd1, 0xf4, 0xc7, 0x33, 0xc0, 0x68, 0x03, 0x04, 0x22, 0xaa, 0x9a, 0xc3, 0xd4, 0x6c, 0x4e,
        0xd2, 0x82, 0x64, 0x46, 0x07, 0x9f, 0xaa, 0x09, 0x14, 0xc2, 0xd7, 0x05, 0xd9, 0x8b, 0x02, 0xa2,
        0xb5, 0x12, 0x9c, 0xd1, 0xde, 0x16, 0x4e, 0xb9, 0xcb, 0xd0, 0x83, 0xe8, 0xa2, 0x50, 0x3c, 0x4e,
    };
    uint8_t block[CHACHA20_BLOCK_SIZE];
    chacha20Block(key, 1, nonce, block);
    CHECK_EQUAL(memcmp(block, expected, sizeof(block)), 0);
}

// RFC 8439, appendix A.1, test vectors 1 to 4: the state at the end, word by word.
TEST(chacha20MatchesRfc8439sAppendixVectors) {
    static constexpr uint32_t expected[4][16] = {
        {0xade0b876, 0x903df1a0, 0xe56a5d40, 0x28bd8653, 0xb819d2bd, 0x1aed8da0, 0xccef36a8, 0xc70d778b, 0x7c5941da,
         0x8d485751, 0x3fe02477, 0x374ad8b8, 0xf4b8436a, 0x1ca11815, 0x69b687c3, 0x8665eeb2},
        {0xbee7079f, 0x7a385155, 0x7c97ba98, 0x0d082d73, 0xa0290fcb, 0x6965e348, 0x3e53c612, 0xed7aee32, 0x7621b729,
         0x434ee69c, 0xb03371d5, 0xd539d874, 0x281fed31, 0x45fb0a51, 0x1f0ae1ac, 0x6f4d794b},
        {0x2452eb3a, 0x9249f8ec, 0x8d829d9b, 0xddd4ceb1, 0xe8252083, 0x60818b01, 0xf38422b8, 0x5aaa49c9, 0xbb00ca8e,
         0xda3ba7b4, 0xc4b592d1, 0xfdf2732f, 0x4436274e, 0x2561b3c8, 0xebdd4aa6, 0xa0136c00},
        {0xfb4dd572, 0x4bc42ef1, 0xdf922636, 0x327f1394, 0xa78dea8f, 0x5e269039, 0xa1bebbc1, 0xcaf09aae, 0xa25ab213,
         0x48a6b46c, 0x1b9d9bcb, 0x092c5be6, 0x546ca624, 0x1bec45d5, 0x87f47473, 0x96f0992e},
    };
    const uint32_t counters[4] = {0, 1, 1, 2};
    uint8_t keys[4][CHACHA20_KEY_SIZE] = {};
    keys[2][31] = 0x01;
    keys[3][1] = 0xff;
    const uint8_t nonce[CHACHA20_NONCE_SIZE] = {};
    for (unsigned vector = 0; vector < 4; vector++) {
        uint8_t block[CHACHA20_BLOCK_SIZE];
        chacha20Block(keys[vector], counters[vector], nonce, block);
        for (unsigned word = 0; word < 16; word++) {
            CHECK_EQUAL(wordOf(block, word), expected[vector][word]);
        }
    }
}
