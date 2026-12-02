# Time

Covers: `src/time/`, `src/lib/wide.h`

The kernel's clock: the invariant TSC, its rate found once at boot, read as nanoseconds since the kernel started. The kernel reads time only through it (CLAUDE.md rule 8). The research, sources and numbers: `docs/research/TIME.md`. Tests: `tests/clock_test.c`, `tests/tsc_test.c`, `tests/wide_test.c`, `boot-test`'s lines and `boot-untrusted-tsc-test`.

## The arithmetic

- **`clockRead`** (`src/time/clock.c`): `ns = baseNs + ((cycles - baseCycles) × mult) >> 32`, the product 128 bits wide, `mult = 2^32 × 10^9 / hz` rounded. No overflow for 2^64 ns (584 years), so nothing rebases it and no tick keeps it.
- **Precision:** the rounded multiplier is off by at most half a part in `mult` (about 10^9 at 4 GHz): 2.4 GHz reads 1000 s 186 ns long.
- **A new rate** (`clockSetRate`) starts from the time the old one reached at that cycle, so time neither jumps nor goes back. The first rate sets time 0 at its cycle.
- **Cycles before the base** (another core's TSC a little behind) read as the base, never 584 years on.
- **The sequence counter:** base and multiplier are written between two increments, odd while writing; a reader retries until it sees the same even value on both sides, Boehm's seqlock with relaxed atomics. One writer at a time.
- **128-bit division** goes through `wideDivide` (`src/lib/wide.h`, one `divq`): Clang would call compiler-rt's `__udivti3`, which the kernel does not link. A quotient past 64 bits saturates instead of faulting.

## The rate

`src/time/tsc.c` is pure: CPUID's values and the two counters come from the caller.

- **Exact sources first:** a hypervisor's leaf 0x40000010 (kHz, VMware's convention), then CPUID 0x15 when ECX gives the crystal (TSC = crystal × EBX / EAX). Skylake and Kaby Lake leave the crystal 0, so they are measured.
- **Measured against the ACPI PM timer** (3,579,545 Hz, 24 or 32 bits): a reference read is the PM timer between two TSC reads, kept only when they are under 50,000 cycles apart (Linux's `SMI_TRESHOLD`), up to 5 tries, so an SMI or an emulation stall is thrown away. A window runs from one reference until the PM timer has counted its ticks, to the next; three windows, the lowest rate kept, as Linux's `tsc_ref_min`. 10 ms windows, 50 ms under a hypervisor, as Linux.
- **A dead PM timer** (all ones at the port) gives up once 10 GHz would have counted the window, so the boot goes on to the next source.
- **CPUID 0x16's base clock** is the last resort, nominal. Without any source the kernel panics.

## At boot

`src/time/kernel_clock.c`, the kernel's glue:

- **`clockMarkBoot`**, the first thing `kernelMain` does, reads the TSC: time counts from there. Lines logged before the clock starts show 0, as Linux's first lines.
- **`clockStart`**, once ACPI's tables are read (the FADT gives the PM timer's port and width), before the interrupts:
  - **the invariant bit** (CPUID 0x80000007 EDX bit 8) is required; without it the kernel panics, `the TSC is not invariant, so it cannot be the clock (tsc=reliable trusts it)`. `tsc=reliable` (Linux's name) trusts it with a warning: QEMU's software CPU never sets the bit, so every boot test but `boot-untrusted-tsc-test` passes it.
  - **AMD**, family 10h on and not under a hypervisor: DE_CFG's bit making `lfence` dispatch-serializing is set, and HWCR's TscFreqSel checked, Linux's `[Firmware Bug]: TSC doesn't count with P0 frequency!` without it.
  - **the rate** as above, then the clock goes to the log (`kernelLog.clock_ns`), so its own lines carry the time: `tsc: Detected 2399.987 MHz TSC, from the PM timer` and the windows used; CPUID 0x16's base clock too when it is more than 1% off.
- **`clockNow`** is `lfence; rdtsc` (`cpuReadTsc`, Linux's `rdtsc_ordered`), a multiply and a few loads; 0 before `clockStart`.
- **Cost:** reading only; idle costs nothing. Boot: three windows, 30 ms on hardware, 150 ms in QEMU.

## Not yet

- **Refinement** after ~1 s against the PM timer, accepted within 1%, comes with the timer (stage 4 on `ROADMAP.md`).
- **Across cores:** TSC_ADJUST and the warp test come when the other cores start.
