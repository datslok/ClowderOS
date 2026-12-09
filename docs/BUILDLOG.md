# Build log

When each roadmap item was built, why, what was measured, and what was tried and dropped, grouped by phase. Numbers are as measured then.

When a roadmap item is ticked off, add its story here in the same branch (at most 10 bullets a branch).

**Parts:** each at most 30 KB; when this file would pass its budget, a finished phase moves to its own part, or a long phase's first steps to a part of their own.

| Part | Holds |
|---|---|
| [docs/buildlog/phase-0.md](buildlog/phase-0.md) | The planning, and phase 0: foundations |
| [docs/buildlog/phase-1-part-1.md](buildlog/phase-1-part-1.md) | Phase 1 to logging: the docs checks, the boot hand-over, the log and the panic |
| [docs/buildlog/phase-1-part-2.md](buildlog/phase-1-part-2.md) | Phase 1 from the console on: the screen console, the settings, the symbols, the banner, the review |
| [docs/buildlog/phase-2-part-1.md](buildlog/phase-2-part-1.md) | Phase 2 to the buddy's caches: the research, the mem functions, the page tables, the per-page array, the buddy |
| [docs/buildlog/phase-2-part-2.md](buildlog/phase-2-part-2.md) | Phase 2 from the slab on: the slab, random numbers, vmalloc, the stats, the stress tests, the review |
| [docs/buildlog/phase-3-part-1.md](buildlog/phase-3-part-1.md) | Phase 3 to the faults on purpose: the USB stick, the first real boot, the GDT and TSS, the interrupt table, the fault report, the IST stacks |
| [docs/buildlog/phase-3-part-2.md](buildlog/phase-3-part-2.md) | Phase 3 from ACPI's tables to the machine checks: the MADT and FADT, the APIC and IOAPICs, the TSC clock, the one-shot timer, the NMI's entry, the machine checks |
| [docs/buildlog/phase-3-part-3.md](buildlog/phase-3-part-3.md) | Phase 3's cores to the page caches: the locks, per-core data, the cores started, the topology, the vectors, the TSC across cores |
| [docs/buildlog/phase-3-part-4.md](buildlog/phase-3-part-4.md) | Phase 3 from the corrected errors' interrupts to NMIs across cores: the HPET clock, the kernel's own trampoline, the MTRRs, the boot tests at once |
| [docs/buildlog/phase-3-part-5.md](buildlog/phase-3-part-5.md) | Phase 3 from the slab's own drain to its close: the TLB shootdowns, KASLR, the reseed, serial commands, the shared timer, the laptop on both timers, the review |
| [docs/buildlog/phase-4-part-1.md](buildlog/phase-4-part-1.md) | Phase 4 to user mode: the scheduler, the output and heredoc hooks, PELT, the plant tool, the pinned runner |
| [docs/buildlog/phase-4-part-2.md](buildlog/phase-4-part-2.md) | Phase 4 from user mode to hello world: address spaces, the `syscall` entry, the vector registers, ELF loading, copies from user memory, `write` |
| [docs/buildlog/phase-4-part-3.md](buildlog/phase-4-part-3.md) | Phase 4's memory calls: a space's regions, the page fault, `mmap`, `brk`, `arch_prctl`, `mprotect`, `madvise`, `mremap` |
| [docs/buildlog/phase-4-part-4.md](buildlog/phase-4-part-4.md) | Phase 4 from what a libc calls on to page-table isolation: the hello worlds, processes, limits, `rseq`, the second table, the switch, PCID |
| This file | Phase 4 from the hooks against two mistakes on: the speculation defences, the vDSO, user and system time |

---

## Phase 4: Processes and system calls

### `hooks-python-sed`: two repeated mistakes blocked (Dec 8, 2026)

- The user's go: Python left at its prompt (4 times) and `sed -i` by line number (3) are refused before they run.
- `/dev/null` does not help on Windows: Python takes it for a console and shows its prompt all the same.
- Planted bugs: 12 of 12 caught, after one missed: `-c"code"` without a space would have been refused.

### `speculation-choice`: speculation defences, stage 1, the choice (Dec 8, 2026)

- Linux's `cpu_set_bug_bits` and `cpu_select_mitigations` (master of Dec 7, 2026) as pure functions, so made-up CPUs test them. Meltdown's own list in `mm/pti.c` went into them.
- The tables were typed by hand, then compared with Linux's source by a script: 56 rows of models and 36 microcode revisions, no difference.
- Zen 3 and 4 tell of SRSO's microcode only by taking an MSR write or faulting on it: the kernel's first MSR write that may fault.
- `mitigations=off` had to reach page-table isolation too, as in Linux.
- The log lines come after the cores are woken, so they do not push the screen test's first line off its 45 rows.
- Planted bugs: 18 of 18 caught by the unit tests.

### `code-patching`: speculation defences, stage 2, code patched at boot (Dec 8, 2026)

- Linux's alternatives, smaller: each place starts as a NOP, so no instruction decoder is needed. 18 places; 14 patched on QEMU's fullest CPU.
- Planned before SMAP is turned on; done just after, once the console can show a panic. Nothing sets AC that early, so a missing CLAC does no harm.
- One store a place keeps NMIs harmless, as an interrupt never splits its own core's store; Linux stops NMIs.
- Found while planning: the kernel's code was writable through the direct map. Read-only there now, 452 KiB with the read-only data.
- Planted bugs: 13 unit and 6 boot, 2 missed at first (no RAM below the kernel in the direct map's test; `boot-cpu-max-test` not reading the patch line), both tests extended.

### `verw`: speculation defences, stage 3, the CPU's buffers (Dec 8, 2026)

- VERW at five places, patched in; 23 places in all. The sixth, before a halt, is a plain test: nothing beside a halt.
- VERW finds its word by its distance from RIP, wrong once the instruction is copied to its place. A byte in the row says where the distance sits, so no decoder is needed.
- `patchHolds` corrects the distance with the same code as the writing, so a wrong correction would pass it; the boot works out each VERW's target apart.
- The new AVX-off boot test failed at first: `test-user`'s program trusted CPUID and never asked XGETBV, so it ran AVX the kernel had turned off.
- Not seen working: the clearing and microcode's switches, which QEMU lacks.
- Planted bugs: 10 of 10 by the unit tests, 6 of 6 by boots. One way out losing its VERW shows only as the count of places, so `boot-patch-all-test` wants 23 of 23.

### `branch-switches`: speculation defences, stage 4, Spectre v2's first part (Dec 8, 2026)

- Stage 4 split in four: what is set once and what cleans up, IBRS at entry, retpolines, ITS. This part finishes Spectre v2 on a Zen 4 with one bit of EFER.
- No new patching needed: the history's loop is a call patched in, the return predictor's fill a jump over it patched in, so before the patching the fill simply runs.
- The jump was first two bytes worked out by hand. Planted a byte too far it lost r15 at every thread switch, and two versions of the boot test passed all the same: hardly any code keeps r15 over a switch. Now an ordinary five-byte jump, its target checked at boot as VERW's is.
- Retpolines tried on a scratch build first: the linker lists their 716 places, 1.8% more code.
- Not seen working: the switches, which QEMU's CPU does not name.
- Planted bugs: 10 of 10 by the unit tests, 7 of 7 by boots once the jump was changed.

### `ibrs-entry`: speculation defences, stage 4, IBRS at entry and exit (Dec 8, 2026)

- Followed Linux master's `IBRS_ENTER` and `IBRS_EXIT` and their places in its entries, read in source (Dec 7, 2026).
- The code is out of line, reached by a patched jump, so CPUs without it run 5-byte NOPs, not Linux's taken jumps. It also keeps a `wrmsr` from running before the patching, on a CPU that may lack the register.
- Each place jumps to its own piece, so one target a feature no longer fitted: a row now names its target, checked with the bytes.
- QEMU drops writes to `IA32_SPEC_CTRL`, so a test on it would show nothing. `TSC_AUX` stands in: user mode can read it too, so "off in user mode" is seen, not assumed.
- A kernel thread yielding against a program that only yields runs inside its system calls: a check there without a hook in the dispatch.
- `test-user`'s NMI loop hung when its program ended early; it now stops and gives the exit code.
- Not seen working: the real register, and its cost, which wait for the laptop, if its microcode has IBRS.
- Planted bugs: 4 of 4 by the unit tests, 13 of 13 by boots.

### `retpolines`: speculation defences, stage 4, calls and jumps by pointer (Dec 8, 2026)

- Linux's thunk, bytes and patching (`apply_retpolines`, `emit_indirect`, read in source), without its instruction decoder: every place is a 6-byte call or jump through r11.
- A table of its own, not the NOP places' rows: the code starts safe and the new bytes follow from the old, so 4 bytes a place do.
- The linker's relocations replace objtool's list. The disassembly was added to refuse plain branches, and the two readings are compared.
- That comparison stopped the first full build: the patcher takes the thunk's address with a `lea`, which the record held too. Branches are told apart by their relocation's type.
- The refusal of plain branches caught objects compiled before the flags, which make does not rebuild.
- 2.1% more code, read-only data 572 bytes smaller with the list in it.
- Not seen working: the defence itself and its cost, as QEMU does not guess. Neither of the two real machines needs retpolines by default, unless the laptop's microcode lacks IBRS.
- Planted bugs: 14 of 14 by the unit tests, 10 of 10 by the tool's, 6 of 6 by the build and boots.

### `its`: speculation defences, stage 4, Indirect Target Selection (Dec 8, 2026)

- Neither of the two real machines has the flaw. Built for the CPUs that do, and because safe RET, which the dev PC's Zen 4 needs, rewrites the same returns.
- Linux's way (`its_select_mitigation`, `patch_retpoline`, `patch_return`, read in source), but the jumps for moved calls are made by the build, not in pages allocated at boot.
- Linux judges a padded call by byte 2 of its place, though it ends at byte 5. Counted on our code before building: 34 of 717 places would stay in reach, 25 move for nothing. Read in the source, not tried on a CPU.
- The shared return lies in a second half, so one thunk serves the code before the patching and ITS after it.
- `test-ibrs` now turns retpolines plain, as real IBRS would: the one way to see moved calls run in QEMU, without another switch or boot test.
- 1.8% more code for the returns' longer places, 2.9 KB of jumps, a 4 KB list.
- Not seen working: the defence itself and its cost, as QEMU does not guess.
- Planted bugs: 22 of 22 by the unit tests, one after a test was added; 13 of 13 by the tool's, 9 of 9 by the build and boots.

### `safe-ret`: speculation defences, stage 5, safe RET on Zen 3 and 4 (Dec 8, 2026)

- Stage 5 split in two: this, which the dev PC's Zen 4 needs, and Zen 1 and 2's forms.
- Linux's two functions byte for byte (`srso_alias_untrain_ret`, `srso_alias_safe_ret`), and its interrupt fix-up with November 2026's change for NMIs, read in source.
- The plan had two pages in a stretch of their own; one page mapped twice does, as only the virtual addresses matter. It lies in read-only data, so the image's own view of it cannot run.
- Found while planning: our retpoline ended in a plain `ret`, where Linux's goes by the same thunk as every return. Zen 3 uses both defences, so it would have been a hole; with retpolines on a CPU with ITS it already was one.
- An interrupt at an exact instruction without debug registers: leave one waiting, then IRET to the instruction. An NMI the same way from inside an NMI's handler.
- Not seen working: the defence itself and its cost, as QEMU does not guess; both wait for a boot of the dev PC.
- Planted bugs: 21 of 21 by the unit tests, 11 of 11 by the build and boots.

### `zen2-returns`: speculation defences, stage 5, returns on Zen 1 and 2 (Dec 8, 2026)

- Linux's `retbleed_untrain_ret` and `srso_untrain_ret` byte for byte, IBPB at entry, STIBP always on. Neither real machine needs the returns' part; STIBP reaches any AMD CPU that says it prefers it always on.
- Found while reading Linux: Zen 2's own switch (`init_spectral_chicken`), which was not in the plan. `mitigations=off` leaves it on, as in Linux.
- `PATCH_OR`, so one place can take one of several instructions: a place for each defence would have put two more NOPs in every entry on every CPU. IBPB shares IBRS's place, as one is AMD's and the other Intel's.
- The log's `32 of 62 places` became `32 places`: rows and places are no longer the same count, and the total changed every boot test's line when one was added.
- A planted bug got through: Zen 2's returns left plain, the log still saying safe RET, as it printed the choice. It now names what the first return jumps to, read from the code.
- IBPB at entry is tested without a setting of its own: QEMU takes any command, so a Zen 4 not saying it is QEMU's is found to have SRSO's microcode.
- Not seen working: the defences themselves and their cost, as QEMU does not guess.
- Planted bugs: 18 of 18 by the unit tests, 10 of 10 by the boots, the one above once the log was changed.

### `between-programs`: speculation defences, stage 6, between programs (Dec 8, 2026)

- Followed Linux's master of Dec 7, 2026 (`36727e33dc6a`): `ssb_prctl_set`, `ib_prctl_set`, `cond_mitigation`, `__speculation_ctrl_update`, `amd_set_core_ssb_state`.
- Found while reading: Linux looks for an IBPB only when the address space changes, so a thread that asked, run after a sibling that did not, keeps the guesses of the program before both. Ours looks at every switch to a user thread.
- The same gap after `prctl` itself: Linux's note of who ran last is not updated by it. Ours marks the core at once.
- The check is in the scheduler, not behind a hook: a call by pointer at every switch would cost more than the few compares it saves.
- `test-ibrs`'s stand-in register now carries bits no defence uses beside IBRS's, not STIBP's, which follows the thread.
- The first boot test proved nothing: one program finished before the other began. Both now wait for a kernel thread on their core.
- The suite caught a write to `RO_AFTER_INIT` data once sealed, on the `LS_CFG` path alone: `boot-untrain-test` is the one boot that takes it.
- Not seen working: the defences themselves and their cost, as QEMU does not guess; `LS_CFG`, which needs a Zen 1 or older.
- Planted bugs: 19 of 19 by the unit tests, 6 of 6 by the boots.

### `clock-calls`: the vDSO, stage 1, the clocks by system call (Dec 8, 2026)

- Research first (`docs/research/VDSO.md`), from Linux's master of the same day. Found there: no clock call existed, and the kernel did not know the date, so the vDSO had nothing to fall back to.
- Linux rewrites the vDSO's data at each tick, as its 64-bit multiply overflows. Ours is 128 bits wide, so the coming page changes only with the rate or the date.
- Coarse clocks are exact and say 1 ns: there is no tick to be coarse by, and Wine takes the coarse date only at 1 ms or finer.
- 12-hour battery clocks are read too, which Linux's kernel does not do.
- The loader's 17th module was dropped, so `hello_glibc` went missing from the boot test: `BOOT_MAX_MODULES` is 32 now.
- Not seen yet: a real battery clock; the laptop's likely keeps local time, as Windows leaves it.
- Planted bugs: 22 of 22 by the unit tests.

### `vdso`: the vDSO, stage 2, the time without a system call (Dec 8, 2026)

- The kernel's clock moved to a page of its own that every program can read, and the kernel and the library read it by the same inline function. Nothing copies it, so the two cannot disagree.
- Linux refuses to cut a special mapping at all, so a region needs no offset into it: it is always whole.
- The kernel's pages are told from a program's by their physical address, inside the kernel's image: one compare a page freed, no count to keep.
- The stack's tables are built last now, as they tell where the vDSO went; measured first still, so strings too long cost nothing.
- The library is 2.0 KB, one page. Under QEMU, whose cycles mean little: 294 for the clock by the vDSO, 2,604 by system call.
- The fallback is tested by moving an existing boot (`boot-elf-norandmaps-test`) to the HPET, so no boot was added.
- Not seen yet: real hardware, where `call_cost` now times the clock both ways.
- Planted bugs: 18 of 18 by the unit tests, 12 of 12 by the boots and the link.

### `vdso-random`: the vDSO, stage 3, `getcpu` and `getrandom` (Dec 8, 2026)

- Followed Linux's master of the same day (`__cvdso_getrandom_data`, `setup_getcpu`); its checks and their order, the code our own.
- ChaCha20 runs two blocks at once, where Linux's assembly runs one: a refill is exactly two.
- The core's number is stored whole, not packed with a node as Linux's, so it stays right past 4096 cores.
- RDPID is written over LSL at boot. The kernel finds the place by the image's entry point, which a library does not use.
- Clang's unrolled loops pushed the code 110 bytes past one page; without them it fits, 4.0 KB, with the section headers on a second.
- A state wiped in the middle of a draw is tested by drawing onto the state's own generation.
- Under QEMU, whose cycles mean little: 4 random bytes 311 cycles by the vDSO, 3,221 by system call. Not seen yet: real hardware.
- Planted bugs: 11 of 11 by the unit tests, 23 of 23 by the boots, one after it was moved to a boot where it matters.

### `overwatch-hook`: a hook asks before a boot during a game (Dec 8, 2026)

- It asks the user instead of refusing: their rule is "ask first", and a refusal would still stand after their yes.
- Only a command that boots looks at the process list, so other commands cost nothing more.
- Planted bugs: 11 of 11 by its tests.

### `cpu-time`: user and system time, stage 1, the split (Dec 8, 2026)

- The user's choice: measured at every way into the kernel and out, not sampled by a timer on busy cores. Sampling at 100 a second would cost calls nothing, but guesses, tells nothing of a program shorter than 10 ms, and interrupts games.
- illumos measures at each system call too (`syscall_mstate`), macOS on ARM alone; Linux and FreeBSD sample and scale to the runtime. Linux can measure (`VIRT_CPU_ACCOUNTING_GEN`) and calls its overhead significant.
- Two TSC reads and the sum took 58 cycles on Zen 4, timed in a Windows program. Not seen yet: the whole call's cost on real hardware.
- Only user mode is counted, so the scheduler's switch is unchanged.
- A sum and a stamp apart would need a sequence count for readers on other cores; one signed word needs none.
- `getrusage` is a stage of its own: the faults, switches and peak memory it tells are not counted yet, and zeros would be wrong.
- Planted bugs: 13 of 13 by the unit tests, 7 of 7 by the boots. Exceptions not counted passed until `clock_check` looked at user mode again after its page faults.

### `getrusage`: user and system time, stage 2 (Dec 8, 2026)

- One exact atomic counter of pages a space, where Linux has one a core: faults here already write the space's lock, and the counter shares its cache line. With per-region locks that no longer holds, so the roadmap's line on them names it.
- The peak is noted as pages go, never as they come, so growing costs one addition.
- `mm/` sits below the scheduler, so a populate returns its page faults and `syscall/` adds them to the thread.
- Programs cannot sleep yet, so a boot sees only involuntary switches (`rseq_check`); the voluntary ones are the unit tests'.
- The tests of regions now also hold the counter against the page tables each time they check a space.
- Stage 1's check that page faults are mostly kernel time failed once in the suite, why not proven; the user's answer: a busy PC must not fail a test. It now asks for at least so much time of each kind, which load only adds to.
- Planted bugs: 22 of 22 by the unit tests, 5 of 5 by the boot. Three passed at first: the vDSO's pages, the loader's, and a populate running out of memory had no test.

### `busy-proof-boots`: no boot test fails on a busy PC (Dec 9, 2026)

- The user's rule (Dec 8): a busy PC must not fail a test. How fast the balance and the kick go stays the unit tests', on a fake clock.
- `test-wake` caught a wake that never preempts by 1 ms: 51.07 ms against its 50, as a new thread's first slice is half of its 100 ms. Now each of 100 tries fails.
- Tested by suspending QEMU for 30-400 ms at random moments, its clock going on: no load on the PC. The old `boot-test` failed 2 of 4 so; `test-balance` took up to 202 ms, past its old 100.
- Windows starts a wait's timeout anew at each suspension: frozen every few ms, QEMU's 1.5 s timer came 20 s late, and so did a bare 1.5 s wait outside QEMU. Boots with long timers get gaps of 0.15-0.4 s.
- Not QEMU's `-icount`, whose clock ignores load: from memory, it runs every core on one thread, hiding races.
- Planted bugs: 3 of 3 by the boots.

### `mm-users`: a space's memory freed at its last thread's exit (Dec 9, 2026)

- Before, a core going idle after a program's exit kept its space loaded for kernel threads, and every page of it with it, until it next ran another program: on an idle core with no ticks, maybe never.
- Linux's split, read in its master `tlb.c`, `exit.c` and `fork.c` (Dec 7-9): `mm_users` frees the memory (`mmput`, `exit_mmap`, then `mmdrop`), `mm_count` the struct. Before tables are freed, every core in `mm_cpumask` gets the flush, lazy ones too; a lazy one switches to `init_mm`, "barely slower than a minimal flush".
- The exit does it in the dying thread (`exit_mm`), where it may call other cores, not after the switch as before.
- The mark stays when a core loads another space, as Linux's x86: clearing it at each switch writes a shared line each time. The cost moves to the space's end: one interrupt a core that ever ran it, usually none.
- The kernel's tables got a PCID space ID of their own: with an unused slot's 0, a slot taken over for them would have kept its old space's entries.
- The boot core runs its tests with interrupts off, so a last put there that must call CPU 1 panics: `test-elf` now puts its reference before the thread runs, and `test-spaces` turns interrupts on around its puts.
- Planted bugs: 9 of 9 by the unit tests, 1 of 1 by the boot.

### `freed-tables`: lazy cores called off before an unmap frees tables (Dec 9, 2026)

- Before, an unmap flushed only its own core and raised the generation; a core lazy in the space, running kernel threads, would flush at its next switch, and until then could read a freed table, reused, while speculating.
- Linux's `native_flush_tlb_multi` (master `tlb.c`, Dec 7): with `freed_tables` the IPI goes to every core in `mm_cpumask`, lazy ones included, which switch to `init_mm`; without, lazy ones are skipped. Done the same, the lazy core's mark cleared at once rather than at a later "wrong CPU" flush, saving the next unmap its interrupt.
- A batch fills and is flushed when the next entry comes: a table arriving then marks the batch first, so that flush, made after the table was unhooked, is the table's. A test across a 2 MiB line counts the calls exactly.
- A core running the space reloads it at the new generation, a full flush; only reachable with `clone`, whose roadmap line flushes ranges there.
- `smpCallCores` now holds preemption off itself: `mm-users` called it with preemption on, where a moved thread would share its old core's request slot.
- Planted bugs: 10 of 10 by the unit tests, 1 of 1 by the boot.

### `mlock`: `mlock`, `mlock2`, `munlock`, stage 1 (Dec 9, 2026)

- Read in Linux v6.12's and master's `mlock.c` (Dec 9), with 6.12's `mmap.c`, `mremap.c`, `mprotect.c`, `madvise.c` and master's `gup.c`. With no reclaim yet, a lock marks, counts and populates; Linux's per-page `PG_mlocked` waits for reclaim.
- `locked_vm` is counted where every region's edges and flags change, beside `total_vm` and `data_vm`, instead of Linux's by-hand updates in each call: unmaps, moves and stack growth keep it with no code of their own.
- Linux's oddity kept: `mlock` of a `PROT_NONE` region locks it and answers `-ENOMEM` (its populate's `-EFAULT`).
- `MREMAP_DONTUNMAP` unlocks only the block it leaves, as Linux's master (`needs_pre_split`); 6.12 unlocked the whole old region and left `locked_vm` off. It costs one more region record, had before the move.
- The populate with its errors told and `mmap`'s that ignores them are one walk; regions locked on fault are skipped by both, as `populate_vma_page_range`.
- Planted bugs: 22 of 22 by the unit tests (one first missed: populate's rounding, whose test crossed a region's edge, where the walk rounds anyway), 6 of 6 by the boot in the system call layer.

### `mlockall`: `mlockall`, `munlockall`, stage 2 (Dec 9, 2026)

- Read in Linux v6.12's `mlock.c` (`sys_mlockall`, `apply_mlockall_flags`) and `mmap.c` (`do_mmap`, `mmap_region`, `sys_brk`, `do_brk_flags`, `_install_special_mapping`).
- The space keeps Linux's `def_flags` as `defaultFlags`; `mmap` and `brk` add it to each new region, so `MCL_FUTURE` is one OR a call.
- `mmap` now populates any region made locked, not only `MAP_LOCKED`'s: Linux's own test on `vm_flags`.
- Linux's oddities kept: the default does not stack (`MCL_CURRENT` after `MCL_FUTURE` clears it), and a `MAP_DROPPABLE` mapping made under `MCL_FUTURE` is locked and counted, as 6.12's `mmap_region` clears the lock only for special mappings.
- `brk`'s populate range comes from a pure `brkPopulateRange` beside `brkChange`, so the unit tests check it without changing `brkChange`'s callers.
- Planted bugs: 16 of 16 by the unit tests (one first missed, a plant that changed nothing: `<` for `<=` where equal gives an empty range anyway), 6 of 6 by the boot in the system call layer.

### `test-elf-skip`: programs left out of `test-elf` on purpose (Dec 9, 2026)

- Why: the laptop run for PCID panicked in QEMU first, as `clock_check` wants the boot test's fixed date, and `test-elf` refuses a missing program, so a lost module cannot pass unseen.
- `test-elf-skip=` names the programs; an unknown name refuses the whole word, so a typo shows as a settings error rather than a silent run.
- `test-elf` became a table of its 19 programs, one loop running them; `stack_check_pie` and `vdso_check`, with checks of their own, keep a function each. The log lines are unchanged.
- Two copies of a comma-splitting loop (`hpet=`'s; `mitigations=` and `retbleed=`'s) became one, `valueEachWord`, which `test-elf-skip=` uses too; `panic_sys_info=`'s stops at an empty word, as Linux's, and keeps its own.
- `boot-elf-norandmaps-test` leaves two programs out (their modules too), by two words, and a third word with `call_cost` and an unknown name, refused whole, so `call_cost` still runs.
- Planted bugs: 5 of 5 by the unit tests, 6 of 6 by the boot (one first only broke the build, redone).
