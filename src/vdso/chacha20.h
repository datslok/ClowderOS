// ChaCha20 for the vDSO's getrandom, in assembly so that no part of the key is ever on the stack: a compiler may put it
// there, where it would stay.
#pragma once

#include "lib/chacha20.h"

#include <stddef.h>
#include <stdint.h>

// Two blocks at once.
static constexpr size_t CHACHA20_PAIR_SIZE = 2 * CHACHA20_BLOCK_SIZE;

// pairs (at least 1) pairs of blocks under key to output, which may lie over the key; nonce 0, a 64-bit block counter
// as Linux's, left at the next block. No vector register keeps anything of the key or the output. sysv_abi, so the
// Windows tests run the same assembly.
[[gnu::sysv_abi, gnu::visibility("hidden")]] void
vdsoChacha20Pairs(uint8_t *output, const uint8_t key[CHACHA20_KEY_SIZE], uint64_t *counter, size_t pairs);
