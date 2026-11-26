# Random numbers in the kernel

Where the kernel gets random numbers, for the slab's hardening first, then KASLR, `getrandom` and `/dev/urandom`: from Linux, FreeBSD, RFC 8439 and the CPU's own instructions. Written Nov 26, 2026, before the code.

Tags: **[read]** is stated in a source, **[inf]** is our inference, **[unverified]** was recalled or summarised, not read in the source itself.

## Sources

- Linux (github.com/torvalds/linux, master): `drivers/char/random.c`, `arch/x86/include/asm/archrandom.h`, `arch/x86/kernel/cpu/rdrand.c`, `arch/x86/kernel/cpu/amd.c`, `mm/slub.c`.
- FreeBSD (github.com/freebsd/freebsd-src, main): `sys/libkern/arc4random.c`.
- RFC 8439, "ChaCha20 and Poly1305 for IETF Protocols" (2018): the block function, sections 2.1-2.3, and its test vectors (2.1.1, 2.3.2, appendix A.1).
- Agner Fog, "Instruction tables" (agner.org/optimize): RDRAND and RDSEED on Zen 2, 3 and 4.
- D. J. Bernstein, "Fast-key-erasure random-number generators" (blog.cr.yp.to/20170723-random.html), which Linux cites.

## The CPU's instructions

| CPU (Agner) | RDRAND r64, cycles each | RDSEED r64, cycles each |
|---|---|---|
| Zen 2 | about 3700 | about 3700 |
| Zen 3 | about 75 | about 6100 |
| Zen 4 | 65 | about 85000 |

- **RDRAND** gives a number from the CPU's own generator, reseeded from its noise source; **RDSEED** gives the noise source's output, for seeding [read, Agner; the meaning inf].
- **Linux's use:** RDRAND retried up to 10 times (`RDRAND_RETRY_LOOPS`), RDSEED once [read]. At boot `x86_init_rdrand` reads 8 RDRAND samples and turns RDRAND and RDSEED off unless at least 5 of the 7 steps change the value: "RDRAND is not reliable on this platform; disabling." [read].
- **AMD's bugs in Linux:** RDRAND is turned off only on families 15h and 16h, across suspend (`rdrand=force` turns it back on); RDSEED off on one Zen 2 model (Cyan Skillfish) and on Zen 5 below a fixed microcode, "RDSEED32 is broken" [read]. Zen 4, the dev PC's, keeps both [read].
- **QEMU:** its default CPU has neither; `-cpu qemu64,+rdrand,+rdseed` gives both under TCG [read, tried].

## Linux's generator

- **One pool, a stream cipher:** entropy is hashed into one BLAKE2s pool, whose output keys ChaCha20, "a stream cipher that expands it indefinitely" [read].
- **Per core:** a base key and a per-core one (`struct crng`: key, generation, lock), re-keyed from the base when its generation is stale [read].
- **Fast key erasure:** each request runs a ChaCha20 block and overwrites the key with its first 32 bytes, so a later leak of the state cannot recover earlier output (Bernstein) [read].
- **Batches:** `get_random_u32` and friends hand out 96 bytes a core at a time ("1.5x a ChaCha block"), zeroing each value as it goes out [read].
- **Reseeding:** every 60 s (`CRNG_RESEED_INTERVAL`), sooner early in boot [read].
- **Seeding:** RDSEED first, then RDRAND, then the cycle counter; the CPU's bits are credited when `random.trust_cpu` is on, the default [read].
- **Without a hardware source** Linux gathers jitter from a timer loop [unverified]; in a virtual machine that is weak [inf].

## FreeBSD's

- `arc4random` is ChaCha20 too, one per core, seeded from random(4) and reseeded after 64 KiB or 300 s [read].

## The slab's hardening in Linux

- **Free pointers:** with `CONFIG_SLAB_FREELIST_HARDENED`, a free object's next pointer is stored as `ptr ^ s->random ^ swab(ptr_addr)`: XORed with a per-cache secret and its own address, byte-swapped [read]. Only debugging checks a decoded pointer lands on an object of the slab (`check_valid_pointer`); without it a naive check catches an object pointing at itself [read].
- **Shuffled slabs:** with `CONFIG_SLAB_FREELIST_RANDOM`, each cache has one random order of its slots, made at boot; each new slab starts at a random place in it and walks it around [unverified, from summaries of `mm/slub.c`]. So every slab's order is a rotation of the same one [inf].

## The plan

- **ChaCha20's block** in `lib/`, checked against RFC 8439's vectors. In the kernel without SSE, so scalar: about 4-5 cycles a byte [unverified], about 20 for a 32-bit number against RDRAND's 65 [inf].
- **A generator** on it, as Linux's per-core one: fast key erasure, a few blocks at a time, every value zeroed as it goes out; `randomBelow` as Linux's `get_random_u32_below` (Lemire's method, no bias). One per core; one core until phase 3.
- **Seeded at boot** from RDSEED and RDRAND XORed with the cycle counter, after Linux's 8-sample check. With neither working, the kernel panics: a weak seed would make every secret guessable [inf]. QEMU runs with `+rdrand,+rdseed`.
- **Reseeding** each minute, as Linux, once phase 3 brings a clock.
- **The slab's hardening:** Linux's encoded free pointers, plus every decoded one checked to land on a slot of its slab, always (only refills read them, past the magazines); and a fresh shuffle for every new slab, not a rotation of one order, so one slab's order says nothing of another's.

**What it costs:** a block of ChaCha20 per 64 bytes handed out; 8 RDSEED and 8 RDRAND at boot, for Linux's check (about 0.2 ms on Zen 4) [inf]. Idle costs nothing.
