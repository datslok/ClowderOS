# Defences against speculation attacks

What a CPU's guesses can leak besides Meltdown (`docs/research/KPTI.md`), what Linux does on each CPU, and our plan. Built so far: the choice, VERW and the branches' switches (`docs/architecture/speculation.md`), the patching (`docs/architecture/code-patching.md`), retpolines and ITS's defence (`docs/architecture/retpolines.md`), the returns' on Zen 1 to 4 (`docs/architecture/safe-return.md`), those between programs (`docs/architecture/between-programs.md`).

Read: Linux master of Dec 7, 2026 (`36727e33dc6a`): `arch/x86/kernel/cpu/bugs.c`, `common.c`, `amd.c`, `arch/x86/include/asm/nospec-branch.h`, `arch/x86/lib/retpoline.S`, `arch/x86/entry/entry_64.S`, `calling.h`, `entry.S`, `arch/x86/mm/tlb.c`, `Documentation/admin-guide/hw-vuln/srso.rst`; QEMU master's `target/i386/cpu.c` and `misc_helper.c`. Marks: [read] read there, [search] from a web search's summary, [inf] our own reasoning, [ran] tried here.

## The problem

A CPU runs ahead on guesses: where a jump goes, where a function returns to. A wrong guess is undone, but what it loaded stays in the cache and can be timed. A program can train the guesses so that the kernel, for a moment, runs code of the program's choosing. Other flaws leave the kernel's data in small buffers inside the core, which the next program can sample.

## What Linux does by default [read]

| Flaw | Kaby Lake (06-8E) | Zen 4 (family 19h) |
|---|---|---|
| Spectre v2: trained jumps in the kernel | IBRS, set at every entry and cleared at every exit, as the CPU also has Retbleed; retpolines if its microcode lacks IBRS | Automatic IBRS: one EFER bit, set once |
| The return predictor over a thread switch | 32 entries filled at each switch | Nothing: Automatic IBRS covers it |
| SRSO (Inception): trained returns in the kernel | Not affected | Safe RET: every kernel return through a thunk, an untraining call at every entry |
| Buffers sampled | MDS, MMIO Stale Data: VERW last on every way to user mode | TSA: the same VERW |
| Between programs | IBPB at a switch, for programs that ask by `prctl` or seccomp's setting | The same; STIBP always on where the CPU prefers it |
| SRBDS, GDS | Microcode's own, on unless turned off | Not affected |
| Speculative store bypass | By `prctl` | By `prctl` |

- **Microcode decides much of it.** VERW clears nothing without it; IBRS and IBPB on Kaby Lake came with it; SRSO's IBPB needs it (`IBPB_BRTYPE`). For TSA, Linux compares the revision with a table (`amd_tsa_microcode`; 19h model 61h stepping 2: `0x0a60120a`). Its newest for Kaby Lake 06-8E stepping 9 is `0xf6`.
- **Safe RET on Zen 3 and 4** (`srso_alias_untrain_ret`, `srso_alias_safe_ret`): two functions in one 2 MiB stretch, bits 2, 8, 14 and 20 of their addresses clear in the first and set in the second, so they share a slot in the branch predictor. The call at entry throws out what a program planted there.
- **An interrupt inside the safe return** undoes it: the interrupted `ret` is later run with the program's training. `FIXUP_INTR_SAFERET` finishes the return in the saved frame. v6.12 lacks it; AMD's bulletin SB-7061 [search].
- **Code patched at boot:** the compiler sends each return and each indirect jump to a thunk; objtool lists the places; at boot each becomes what the CPU needs, a plain `ret` or `call *%r11` where nothing is.
- **Settings:** `mitigations=`, `spectre_v2=`, `spectre_v2_user=`, `retbleed=`, `spec_rstack_overflow=`, `mds=`, `mmio_stale_data=`, `tsa=`, `spec_store_bypass_disable=` and others. The state is read in `/sys/devices/system/cpu/vulnerabilities/`.

## The cost

- **It grows with entries to the kernel and, for safe RET, with the kernel's own returns,** each mispredicted on purpose. A game's own code pays nothing between calls [inf].
- **Measured by others [search]:** IBRS on Skylake 22-32% under `retbleed=off` in some kernel-heavy tests, `retbleed=stuff` 8-16% (the call depth patches' cover letter, whose rows the summary did not name); SRSO on a Zen 3 server up to 54% in single workloads, IBPB mostly the worst mode and safe RET a smaller loss (Phoronix). No Zen 4 desktop or game numbers found.

## The plan [inf]

- **Patching at boot, as Linux.** The kernel has 993 returns and 736 indirect calls and jumps [ran], too many to assemble twice as the entries are for KPTI, and a thunk left in place would cost CPUs that need none. Patched once, before the other cores start and before the code is made read-only, so no live patching is needed.
- **The compiler's side works:** our Clang takes `-mfunction-return=thunk-extern`, `-mretpoline-external-thunk` and `-mindirect-branch-cs-prefix`, and leaves a relocation at each place [ran].
- **Retpolines' list of places:** linked with `--emit-relocs`, a scratch build named all 716 (671 calls, 45 jumps, no conditional ones), all to the thunk for r11; code grew 1.8% (307,673 to 313,241 bytes), read-only data shrank 3.4% as `switch` tables go. Three indirect calls stay, in assembly: `archThreadStart`, the trampoline's and one by rcx [ran]. The code lies first in the image, so a table of offsets into it, linked in by a second pass, moves none of them [inf].
- **Safe RET's addresses and KASLR:** Limine slides the kernel in 4 KiB steps, which would carry into bits 14 and 20. Either the slide goes to 2 MiB steps (19 bits of chance become 10), or the two functions get a mapping of their own, 2 MiB aligned; the second keeps KASLR's strength.
- **Microcode loading is a step of its own:** the files are Intel's and AMD's binaries, which need the user's go (hard rule 11).

## The stages

- **The choice:** which flaws the CPU has, Linux's lists and settings, what is chosen for each; pure, unit tests, a log line; nothing turned on.
- **Patching at boot,** its first users the swapgs LFENCE, CLAC and STAC, before it on every CPU or behind a test.
- **VERW** on the ways to user mode and before idling where Linux does.
- **Spectre v2 in the kernel,** in the four parts `ROADMAP.md` lists: Automatic and enhanced IBRS, IBRS at entry, retpolines, the return predictor filled at a switch, branch history (BHI), ITS.
- **Returns:** safe RET for Zen 1 to 4, Retbleed's on Zen 1 and 2, the interrupt fix-up.
- **Between programs:** IBPB, STIBP and store bypass, by `prctl(PR_SET_SPECULATION_CTRL)`.

## Testing

- **QEMU's TCG names none of IBRS, IBPB, STIBP or Automatic IBRS** [read]. The choice is tested with made-up CPUs. Thunks, fills and VERW are ordinary instructions there, so boot tests can force them on and check that the kernel still runs.
- **That they stop an attack** shows only on real CPUs. For safe RET, Linux's check: the counters `0xc8` (returns) and `0xc9` (returns mispredicted) must agree in the kernel.
