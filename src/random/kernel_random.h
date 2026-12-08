// The kernel's random numbers (docs/architecture/random.md): one base generator, seeded at boot from the CPU's RDSEED
// and RDRAND, each used only when it passes Linux's check, XORed with the cycle counter; reseeded from them on Linux's
// schedule; and a ChaCha20 generator a core (lib/random.h), keyed from the base on its first use after each reseed,
// as Linux's crngs. With neither source, the kernel panics: a guessable seed would make every secret drawn from it
// guessable.
#pragma once

#include "lib/random.h"

#include <stdint.h>

// The boot core, once: the sources checked, the base seeded, where from logged. Panics with no source.
void kernelRandomStart(void);

// The running core's generator, rekeyed first when the base was reseeded since; used with interrupts off.
struct Random *kernelRandom(void);

// The base's next key from the sources that passed the boot's check, so every core rekeys on its next use; from any
// context but an NMI. About 4 RDSEEDs, ~70 us on Zen 4.
void kernelRandomReseed(void);

// The base's generation: a core's generator holding it took its key since the last reseed.
uint64_t kernelRandomGeneration(void);

// The generation written to shown now and after each reseed, once the new key is in place: a program that sees it there
// gets bytes from that key or a later one. While the kernel starts, once.
void kernelRandomShowGeneration(uint64_t *shown);
