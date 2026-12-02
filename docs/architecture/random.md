# Random numbers

Covers: `src/lib/chacha20.c`, `src/lib/chacha20.h`, `src/lib/random.c`, `src/lib/random.h`, `src/arch/random.h`, `src/random/`

The kernel's random numbers, for the slab's hardening first, later KASLR, `getrandom` and `/dev/urandom`. A ChaCha20 generator per core, as Linux's and FreeBSD's, seeded once at boot from the CPU's own instructions. The research, sources and numbers: `docs/research/RANDOM.md`. Tests: `tests/chacha20_test.c`, `tests/random_test.c`, and `boot-no-random-test`.

## ChaCha20

- **`chacha20Block`** is RFC 8439's block function: a 32-byte key, a block counter and a 12-byte nonce make 64 bytes, serialized little-endian. Checked against the RFC's vectors: section 2.3.2's block, and appendix A.1's four.
- **Scalar:** the kernel is built without SSE, so 32-bit words in plain registers, about 4-5 cycles a byte.

## The generator

- **`struct Random`** holds a key and up to 224 bytes to hand out. `randomSeed` sets the key from 32 bytes.
- **A refill** runs blocks 0 to 3 under the key (nonce zero). The first block's first 32 bytes become the next key, so the old one is gone at once: Bernstein's fast key erasure, as Linux's `crng_fast_key_erasure`. The other 224 bytes are handed out in order; the refill's buffer is zeroed.
- **Each byte handed out is zeroed** in the generator, as Linux's batches, so a later look at its memory finds nothing it gave.
- **`randomBytes`, `randomU32`, `randomU64`**; `randomBelow(bound)` is uniform in `[0, bound)` as Linux's `get_random_u32_below`, by Lemire's method: a sample whose low half of sample × bound falls below 2^32 mod bound is drawn again, so no value is likelier. 0 for a bound of 0.
- **One a core**, each seeded from its own core's RDSEED and RDRAND as it starts (`docs/architecture/smp.md`), touched by its own core only, so no lock; interrupts off around it.

## Seeding at boot

`kernelRandomStart`, in `src/random/`, runs after the page-table switch and before memory's slab.

- **Sources:** RDSEED, then RDRAND (`src/arch/random.h`), each when CPUID has it, read 8 times with up to 10 tries a read (Linux's `RDRAND_RETRY_LOOPS`; Linux tries RDSEED once).
- **Linux's check** (`x86_init_rdrand`, `randomSamplesVary`): at least 5 of the 7 steps between the 8 samples change the value, else the source is not used: `random: RDRAND is not reliable on this CPU; not used`.
- **The seed** is every passing source's 8 samples XORed into 4 words, and the cycle counter (`rdtsc`, as Linux's `random_get_entropy`; read for entropy, never as time). XOR keeps it as unpredictable as the best source. The seed is zeroed after use.
- **No source, no boot:** with neither working the kernel panics, `no random source: the CPU has no working RDSEED or RDRAND`, as a guessable seed would make every secret drawn from it guessable. Every x86-64 CPU since 2015 has both, the dev PC's Zen 4 too. Linux would gather timer jitter instead, weak in a virtual machine.
- **QEMU:** the runner gives its default CPU `+rdrand,+rdseed` (`docs/architecture/qemu-runner.md`); `boot-no-random-test` boots the plain `qemu64` and expects the panic.
- **Logged** by the boot core only: `random: ChaCha20 generator seeded from RDSEED and RDRAND`.
- **Reseeding** each minute, as Linux's `CRNG_RESEED_INTERVAL`, comes with phase 3's clock (`ROADMAP.md`).

## Cost

A refill is 4 blocks, about 1200 cycles, for 224 bytes: about 20 cycles a 32-bit number, against RDRAND's 65 on Zen 4. Seeding reads 8 RDSEED and 8 RDRAND once, about 0.2 ms on Zen 4 (RDSEED's 85000 cycles each). 1 KiB or less a core. Idle costs nothing.
