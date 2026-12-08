// getrandom(2), Linux v6.12's drivers/char/random.c. The generator is seeded before any program runs, or the kernel
// panics (random/kernel_random.h), so a call never waits and GRND_NONBLOCK never answers -EAGAIN.
#pragma once

#include "lib/chacha20.h"

#include <stdint.h>

// Linux's flags (include/uapi/linux/random.h).
static constexpr unsigned GRND_NONBLOCK = 1u << 0;
static constexpr unsigned GRND_RANDOM = 1u << 1;
static constexpr unsigned GRND_INSECURE = 1u << 2;

// Defined by the caller (syscall/kernel_syscall.c, or a test's): 32 fresh bytes from the running core's generator.
void getrandomKey(uint8_t key[CHACHA20_KEY_SIZE]);
