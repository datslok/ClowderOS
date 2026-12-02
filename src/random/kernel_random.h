// The kernel's random numbers: a ChaCha20 generator a core (lib/random.h), seeded at boot from the CPU's RDSEED and
// RDRAND, each used only when it passes Linux's check, XORed with the cycle counter (docs/research/RANDOM.md). With
// neither, the kernel panics: a guessable seed would make every secret drawn from it guessable. One core until phase
// 3; reseeded each minute once phase 3 brings a clock.
#pragma once

#include "lib/random.h"

// Seeds the running core's generator, each core from its own RDSEED and RDRAND; the boot core logs where from. Panics
// with no source.
void kernelRandomStart(void);

// The running core's generator, used with interrupts off once phase 3 brings them.
struct Random *kernelRandom(void);
