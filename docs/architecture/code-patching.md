# Code patched at boot

Covers: `src/arch/patch.c`, `src/arch/patch.h`, `src/init/patch.c`, `src/init/patch.h`, `tests/patch_test.c`

Some instructions are needed, or allowed, only on some CPUs. Instead of testing a flag each time, the kernel edits its own code once, at boot, to fit the CPU it runs on: Linux's alternatives.

## A place

`PATCH_IN feature, instruction` (`arch/asm.h`) leaves a NOP as long as the instruction in the code, the instruction itself in the read-only data, and a row (`struct PatchSite`) naming both and the feature.

| Feature | Instruction | Wanted |
|---|---|---|
| `PATCH_SMAP` | CLAC at interrupts' entries, STAC and CLAC around a user copy | SMAP is on |
| `PATCH_FENCE_SWAPGS_USER` | LFENCE after an entry's `swapgs` | The CPU runs ahead past `swapgs`, and page-table isolation is off |
| `PATCH_FENCE_SWAPGS_KERNEL` | LFENCE where an entry skips `swapgs` | FSGSBASE, or SMAP not stopping guesses |

The last two are chosen with the other defences (`speculation.md`), so `mitigations=off` and `nospectre_v1` drop them.

- **NOPs first:** CLAC and STAC fault on a CPU without SMAP, and an exception may come before the patching.
- **Adding one:** a feature in `arch/patch.h`, its name in `init/patch.c`, its bit where `kernelMain` asks for the patching.
- **No address inside:** the instruction runs elsewhere than it was assembled, so one reaching memory by RIP would miss. Linux corrects those; the first such user adds it.

## At boot

`patchKernelCode` runs right after the switch to the kernel's tables: one core, interrupts off, no user code yet.

- **Through the direct map,** as the code is read-only at its own address. That view loses its write right with the data read-only after init (`paging.md`), so nothing can patch later.
- **Every row is checked before any write:** a known feature, 1 to 8 bytes, inside the code, its NOP there. A bad one panics.
- **One store a place,** so an NMI or machine check arriving meanwhile, which runs this same code, finds the old instruction or the new one. Linux stops NMIs instead.
- **Then CPUID,** which makes the core drop what it had fetched, and each place read back at its own address; a wrong one panics.

The other cores start later and see only patched code. As in Linux, the boot core decides for all of them.

`patch: 14 of 18 places in the code: CLAC and STAC, LFENCE where swapgs is skipped` is logged with the defences, as the early lines have no room (`speculation.md`).

**Cost:** a short loop once; after it, a NOP in each place not wanted.

## Tests

- **`tests/patch_test.c`:** the wanted written through the writable view and nothing else, the check after, each kind of bad row refused with nothing written.
- **Boot tests:** `boot-test` (no SMAP), `boot-cpu-max-test`, `boot-speculation-test`, `boot-mitigations-off-test`, and `boot-patch-all-test`, where every place is patched and user code runs.
