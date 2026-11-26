// ChaCha20's block function, RFC 8439 section 2.3: a 256-bit key, a 32-bit block counter and a 96-bit nonce make 64
// bytes no one can tell from random without the key. The random generator's core (lib/random.h), as Linux's and
// FreeBSD's (docs/research/RANDOM.md). Scalar, as the kernel has no SSE: about 4-5 cycles a byte.
#pragma once

#include <stddef.h>
#include <stdint.h>

static constexpr size_t CHACHA20_KEY_SIZE = 32;
static constexpr size_t CHACHA20_NONCE_SIZE = 12;
static constexpr size_t CHACHA20_BLOCK_SIZE = 64;

// The block numbered counter under key and nonce, serialized little-endian as the RFC's.
void chacha20Block(const uint8_t key[CHACHA20_KEY_SIZE], uint32_t counter, const uint8_t nonce[CHACHA20_NONCE_SIZE],
                   uint8_t block[CHACHA20_BLOCK_SIZE]);
