// The vDSO's ChaCha20 in assembly (vdso/chacha20.h) against the kernel's in C, which tests/chacha20_test.c holds to the
// RFC's vectors.
#include "test.h"
#include "vdso/chacha20.h"

#include <string.h>

static void fillKey(uint8_t key[CHACHA20_KEY_SIZE]) {
    for (unsigned index = 0; index < CHACHA20_KEY_SIZE; index++) {
        key[index] = (uint8_t)(index * 37 + 11);
    }
}

// The block at a 64-bit counter: its top half is where the RFC's nonce starts.
static void expectedBlock(const uint8_t key[CHACHA20_KEY_SIZE], uint64_t counter, uint8_t block[CHACHA20_BLOCK_SIZE]) {
    uint8_t nonce[CHACHA20_NONCE_SIZE] = {};
    uint32_t top = (uint32_t)(counter >> 32);
    memcpy(nonce, &top, sizeof(top));
    chacha20Block(key, (uint32_t)counter, nonce, block);
}

static void checkBlocks(const uint8_t *output, const uint8_t key[CHACHA20_KEY_SIZE], uint64_t counter, size_t blocks) {
    for (size_t block = 0; block < blocks; block++) {
        uint8_t expected[CHACHA20_BLOCK_SIZE];
        expectedBlock(key, counter + block, expected);
        CHECK_EQUAL(memcmp(output + block * CHACHA20_BLOCK_SIZE, expected, sizeof(expected)), 0);
    }
}

TEST(vdsoChacha20MatchesTheKernels) {
    uint8_t key[CHACHA20_KEY_SIZE];
    fillKey(key);
    for (size_t pairs = 1; pairs <= 3; pairs++) {
        uint8_t output[3 * CHACHA20_PAIR_SIZE + 1];
        memset(output, 0xcc, sizeof(output));
        uint64_t counter = 5;
        vdsoChacha20Pairs(output, key, &counter, pairs);
        CHECK_EQUAL(counter, 5 + 2 * (uint64_t)pairs);
        checkBlocks(output, key, 5, 2 * pairs);
        CHECK_EQUAL(output[pairs * CHACHA20_PAIR_SIZE], 0xcc);
    }
}

// Past 2^32 blocks inside a pair, and between two.
TEST(vdsoChacha20CountsIn64Bits) {
    uint8_t key[CHACHA20_KEY_SIZE];
    fillKey(key);
    for (uint64_t start = 0xfffffffd; start <= 0xffffffff; start++) {
        uint8_t output[2 * CHACHA20_PAIR_SIZE];
        uint64_t counter = start;
        vdsoChacha20Pairs(output, key, &counter, 2);
        CHECK_EQUAL(counter, start + 4);
        checkBlocks(output, key, start, 4);
    }
}

// As a refill: the last 32 bytes of the two blocks take the key's place.
TEST(vdsoChacha20OverwritesItsKey) {
    uint8_t state[CHACHA20_PAIR_SIZE];
    uint8_t key[CHACHA20_KEY_SIZE];
    fillKey(key);
    uint8_t *inState = state + CHACHA20_PAIR_SIZE - CHACHA20_KEY_SIZE;
    memcpy(inState, key, sizeof(key));
    uint64_t counter = 0;
    vdsoChacha20Pairs(state, inState, &counter, 1);
    checkBlocks(state, key, 0, 2);
}

// Called from assembly, so the registers are seen as it left them: xmm0-11 held the key or the output.
TEST(vdsoChacha20LeavesNothingInRegisters) {
    uint8_t key[CHACHA20_KEY_SIZE];
    fillKey(key);
    uint8_t output[CHACHA20_PAIR_SIZE];
    uint64_t counter = 0;
    uint8_t left[16];
    uint8_t *outputNow = output;
    const uint8_t *keyNow = key;
    uint64_t *counterNow = &counter;
    size_t pairs = 1;
    // clang-format off: it would split the text.
    __asm__ volatile("mov %%rsp, %%rbx; and $-16, %%rsp; call *%[function]; mov %%rbx, %%rsp\n\t"
                     ".irp register, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11\n\t"
                     "por %%xmm\\register, %%xmm0\n\t"
                     ".endr\n\t"
                     "movdqu %%xmm0, %[left]"
                     : "+D"(outputNow), "+S"(keyNow), "+d"(counterNow), "+c"(pairs), [left] "=m"(left)
                     : [function] "r"(vdsoChacha20Pairs)
                     : "rax", "rbx", "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7", "xmm8", "xmm9",
                       "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15", "memory", "cc");
    // clang-format on
    static const uint8_t ZEROS[sizeof(left)] = {};
    CHECK_EQUAL(memcmp(left, ZEROS, sizeof(left)), 0);
    checkBlocks(output, key, 0, 2);
}
