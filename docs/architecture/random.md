# Random numbers

Covers: `src/lib/chacha20.c`, `src/lib/chacha20.h`, `src/lib/random.c`, `src/lib/random.h`, `src/arch/random.h`, `src/random/`

The kernel's random numbers, for the slab's hardening, KASLR, and later `getrandom` and `/dev/urandom`. As Linux's: one base generator seeded at boot from the CPU's own instructions and reseeded from them on a schedule, and a ChaCha20 generator per core keyed from the base. The research, sources and numbers: `docs/research/RANDOM.md`. Tests: `tests/chacha20_test.c`, `tests/random_test.c`, `boot-no-random-test`, and `boot-smp-test`'s reseed check.

## ChaCha20

- **`chacha20Block`** is RFC 8439's block function: a 32-byte key, a block counter and a 12-byte nonce make 64 bytes, serialized little-endian. Checked against the RFC's vectors: section 2.3.2's block, and appendix A.1's four.
- **Scalar:** the kernel is built without SSE, so 32-bit words in plain registers, about 4-5 cycles a byte.

## A core's generator

- **`struct Random`** holds a key, up to 224 bytes to hand out, and the base's generation its key came from. `randomSeed` sets the key from 32 bytes (tests, the stress tests).
- **A refill** runs blocks 0 to 3 under the key (nonce zero). The first block's first 32 bytes become the next key, so the old one is gone at once: Bernstein's fast key erasure, as Linux's `crng_fast_key_erasure`. The other 224 bytes are handed out in order; the refill's buffer is erased (`randomErase`, as Linux's `memzero_explicit`).
- **Each byte handed out is zeroed** in the generator, as Linux's batches, so a later look at its memory finds nothing it gave.
- **`randomBytes`, `randomU32`, `randomU64`**; `randomBelow(bound)` is uniform in `[0, bound)` as Linux's `get_random_u32_below`, by Lemire's method: a sample whose low half of sample × bound falls below 2^32 mod bound is drawn again, so no value is likelier. 0 for a bound of 0.
- **One a core,** touched by its own core only; interrupts off around it.

## The base and the rekey

- **`struct RandomBase`**, Linux's `base_crng`: a key and a generation, one for the machine, behind a spinlock in `src/random/`.
- **A rekey** (`randomRekey`, Linux's `crng_fast_key_erasure` from the base) runs one block under the base's key: its first 32 bytes become the base's next key, the next 32 the core's key; the core's output still to come is dropped.
- **On use, not on reseed:** `kernelRandom` compares the core's generation with the base's (one relaxed load, Linux's `READ_ONCE`) and rekeys only when they differ. A core's generator starts zeroed, generation 0, which the base never holds, so its first use keys it (Linux's per-core `ULONG_MAX`). An idle core does nothing; no core is interrupted by a reseed.

## Seeding at boot

`kernelRandomStart`, in `src/random/`, runs on the boot core after the page-table switch and before memory's slab and KASLR. The other cores do nothing: their first draw keys them.

- **Sources:** RDSEED, then RDRAND (`src/arch/random.h`), each when CPUID has it, read 8 times with up to 10 tries a read (Linux's `RDRAND_RETRY_LOOPS`; Linux tries RDSEED once).
- **Linux's check** (`x86_init_rdrand`, `randomSamplesVary`): at least 5 of the 7 steps between the 8 samples change the value, else the source is not used: `random: RDRAND is not reliable on this CPU; not used`. The sources that pass are kept for every reseed.
- **The seed** is every passing source's 8 samples XORed into 4 words, and the cycle counter (`rdtsc`, as Linux's `random_get_entropy`; read for entropy, never as time). XOR keeps it as unpredictable as the best source. The seed is erased after use.
- **No source, no boot:** with neither working the kernel panics, `no random source: the CPU has no working RDSEED or RDRAND`, as a guessable seed would make every secret drawn from it guessable. Every x86-64 CPU since 2015 has both. Linux would gather timer jitter instead, weak in a virtual machine.
- **QEMU:** the runner gives its default CPU `+rdrand,+rdseed` (`docs/architecture/qemu-runner.md`); `boot-no-random-test` boots the plain `qemu64` and expects the panic.
- **Logged:** `random: ChaCha20 generator seeded from RDSEED and RDRAND; reseeded each minute, each core rekeyed on its next use`.

## Reseeding

- **Linux's schedule** (`crng_reseed_interval`, `randomReseedIntervalNs`): until 120 s of uptime, half the uptime in whole seconds, at least 1 s; then every 60 s (`CRNG_RESEED_INTERVAL`). Early secrets (KASLR's, the slab's) soon stop depending on the boot's seed alone.
- **The fresh words** (`randomGather`, Linux's `extract_entropy`): 4 words, each from RDSEED, else RDRAND, else the cycle counter, from the sources that passed the boot's check; read outside the lock.
- **The new key** (`randomBaseReseed`) is a block under the old key XORed with the fresh words, so it is as hard to guess as the harder of the two; the old key and the words are erased, and the generation moves on (skipping 0). Linux hashes its input pool (interrupt and input timings) with the fresh words by BLAKE2s; that pool comes with phase 6's devices (`ROADMAP.md`).
- **Shown to programs** (`kernelRandomShowGeneration`): the new generation is written to the page they read, once the new key is in place, so the vDSO's generators take a new key too (`vdso.md`).
- **From the boot core's timer** (`reseedExpire` in `src/init/main.c`, armed after the timers start; `random/` sits below `time/`), re-armed each time. Linux runs it from a workqueue; it moves to a worker thread with phase 4 (`ROADMAP.md`).
- **The boot's check** (`checkRandomCores`): a reseed must move the generation, then every core's next draw must hold its generation or a later one: `boot: random: reseeded; all 4 cores took the new key on their next use`.

## Cost

A refill is 4 blocks, about 1200 cycles, for 224 bytes: about 20 cycles a 32-bit number, against RDRAND's 65 on Zen 4. Each draw adds one load and compare of the base's generation. Seeding reads 8 RDSEED and 8 RDRAND once, about 0.2 ms on Zen 4 (RDSEED's 85000 cycles each). A reseed reads 4 RDSEED, about 70 us on Zen 4, once a minute on the boot core; a rekey is one block, about 300 cycles, on a core's first draw after it. 1 KiB or less a core. Idle costs nothing.
