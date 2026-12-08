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
| `PATCH_VERW` | VERW last before each `sysret` and `iret` to user mode | A flaw whose buffers VERW clears |
| `PATCH_BRANCH_HISTORY` | A call to the loop clearing the branch history, at each system call | BHI, without the CPU's own bit or retpolines against it |
| `PATCH_SKIP_RETURN_FILL` | A jump over the return predictor's fill at a thread switch | The fill is not needed |
| `PATCH_IBRS` | A jump to the code that sets, clears, saves or restores IBRS, at each entry and exit | IBRS at entry is chosen |
| `PATCH_IBPB` | At an entry, in IBRS's place: a jump to the code dropping every branch guess | IBPB at entry is asked for |
| `PATCH_SAFE_RETURN`, `PATCH_SAFE_RETURN_ZEN2` | The untraining's call at each entry, and the jump to the code finishing an interrupted safe return (`safe-return.md`) | Safe RET is chosen, on Zen 3 and 4, or 1 and 2 |
| `PATCH_UNTRAIN` | In the same place, the call of Retbleed's untraining | Retbleed's untrained return is chosen |

All but the first are chosen with the other defences (`speculation.md`), so `mitigations=off` drops them, and `nospectre_v1` the LFENCEs.

- **NOPs first:** CLAC and STAC fault on a CPU without SMAP, and an exception may come before the patching.
- **Adding one:** a feature in `arch/patch.h`, its name in `init/patch.c`, its bit where `kernelMain` asks for the patching.
- **Several instructions for one place:** `PATCH_OR` adds another row of the same length to a `PATCH_IN`, Linux's `ALTERNATIVE_2`, so a CPU needing neither runs one NOP. At most one may be wanted; two panic the boot.
- **A longer piece of code** is one instruction too: a call to it, a jump to it and one back, or code always there with a jump over it patched in. A flag's test could itself be guessed wrong.
- **Memory or code reached by RIP:** the instruction runs elsewhere than it was assembled, so its distance to the target would be wrong. Its row says at which byte the distance starts (`PATCH_IN`'s third argument), and the patching corrects it. Linux decodes the instruction instead. The fourth argument names the target, for the check after; the fifth says it is in the safe return's page, which runs elsewhere than in the image.

## At boot

`patchKernelCode` runs right after the switch to the kernel's tables: one core, interrupts off, no user code yet.

- **Through the direct map,** as the code is read-only at its own address. That view loses its write right with the data read-only after init (`paging.md`), so nothing can patch later.
- **Every row is checked before any write:** a known feature, 1 to 8 bytes, a distance inside the instruction, a place inside the code, its NOP there. A bad one panics.
- **One store a place,** so an NMI or machine check arriving meanwhile, which runs this same code, finds the old instruction or the new one. Linux stops NMIs instead.
- **Then CPUID,** which makes the core drop what it had fetched, and each place read back at its own address; a wrong one panics, as does a VERW, call or jump not reaching its row's target.

The calls and jumps by pointer, and the returns, are rewritten in the same step, from lists of their own (`retpolines.md`).

The other cores start later and see only patched code. As in Linux, the boot core decides for all of them.

`patch: 14 places in the code: CLAC and STAC, LFENCE where swapgs is skipped` is logged with the defences, as the early lines have no room (`speculation.md`).

**Cost:** a short loop once; after it, a NOP in each place not wanted.

## Tests

- **`tests/patch_test.c`:** the wanted written through the writable view and nothing else, the check after, an instruction's distance corrected, one missing its target seen, a place with two instructions, each kind of bad row refused with nothing written.
- **Boot tests:** `boot-test` (no SMAP), `boot-cpu-max-test`, `boot-speculation-test`, `boot-mitigations-off-test`, and `boot-patch-all-test`, where every place but IBRS's, safe RET's and the skipped fill is patched and user code runs; `boot-ibrs-test` adds IBRS's, `boot-safe-return-test`, `boot-zen2-return-test`, `boot-untrain-test` and `boot-ibpb-test` have the returns', `boot-mitigations-off-test` the skip.
