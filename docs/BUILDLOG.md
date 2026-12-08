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
| This file | Phase 4 from what a libc calls on |

---

## Phase 4: Processes and system calls

### `libc-hello`: what a libc calls, stage 1, musl's and glibc's hello worlds (Dec 8, 2026)

- Measured before planned (`docs/research/LIBC_START.md`): a `printf` linked with Debian's glibc printed on the kernel as it was, after 10 calls answered `-ENOSYS`; musl's lacked only `writev`.
- The user would not have a test depend on a download that might disappear, nor the repo carry glibc's LGPL duties: our own program tests the calls, musl's finished hello world (22 KB, MIT) is committed, glibc's stays on the PC and is skipped where missing.
- `write` and `writev` share one copy loop over Linux's iterator, so the tty's 2048-byte chunks span segments: a fault in the second segment of a short `writev` writes nothing of the first.
- Linux reads and checks segments one at a time; here they are copied at once and those read whole checked before the fault is answered, which gives the same code with one copy.
- `getrandom` draws one key with interrupts off, however much is asked for, and runs its own stream with them on.
- glibc's two `clock_gettime` calls went away with `getrandom`: they were `malloc`'s fallback.
- Planted bugs: 25 of 25 caught by the unit tests, one after a check was added; 4 of 4 needing a missing page by `boot-elf-test`.

### `glibc-fetch`: glibc's hello world built by anyone (Dec 8, 2026)

- The user asked that others could run the same tests. Committing the program would mean hosting glibc's source too (21 MB, LGPL); the user's idea, a script each developer runs once, shares nothing of glibc's.
- The user's rule from it: only tests may need a download, what the OS needs is hosted in the repo (`CLAUDE.md` rule 11).
- A boot folder's `limine.conf` was written before the program existed, so the first test after the script would have missed the module: the program is now its prerequisite.

### `processes`: what a libc calls, stage 2, processes and IDs (Dec 8, 2026)

- Kernel threads get IDs too, as Linux's, so the IDs live in `src/sched/`, below `src/proc/`; the run queue got one hook, called as a thread begins its exit.
- Both ways a user thread ends (`exit`, a fatal signal) now go through `processExit`, which lets go of the process while the thread can still sleep, as closing files will need.
- The tree never allocates: a take short of a node says so, and the caller allocates one without the lock and tries again. Linux's `idr_preload` fills a store for the worst case first.
- `set_tid_address`'s write at exit waits for `clone`: until then no program's thread shares its space.
- musl's hello world now lacks only `ioctl`; glibc's `rseq`, `prlimit64`, `readlinkat` and `fstat`.
- Planted bugs: 25 of 25 caught by the unit tests, two after a check was added (without the full marks the tree's answers are the same, only slower); 3 of 3 by `boot-elf-test`.

### `limits`: what a libc calls, stage 3, a process's limits (Dec 8, 2026)

- `prlimit64` looks into another process, which may be exiting. `processExit` used to let go of the process at once, so a lookup could have met a freed one. Now a thread keeps its process until its own struct is freed, as Linux's `signal_struct`: no new lock.
- The page counts change where a region's edges or flags do, four small functions, not in each call as Linux's `vm_stat_account`: no way to change a space can forget them. The tests' check of a space compares them with a count of every region.
- The plan was wrong on one point: an unlimited stack does not pick the legacy layout on x86, whose own `mmap_is_legacy` looks only at the personality and the sysctl.
- An unlimited stack can now be asked for, so its growth got Linux's overcommit guess too: one fault cannot grow it by more than RAM.
- `limits_check` failed twice on its own account: a program without writable data may map exactly its limit, and Clang had cut a 14 MiB array down to the byte used.
- glibc's hello world now lacks `rseq`, `readlinkat` and `fstat`.
- Planted bugs: 32 of 32 caught by the unit tests.

### `rseq`: what a libc calls, stage 4, restartable sequences (Dec 8, 2026)

- Linux v7.4-rc5's version, not v6.12's as most of the kernel: an area larger than 32 bytes is left alone when a thread slept in a call and woke on the same core.
- Linux's event flags were not needed: the frame's vector slot tells an interrupt from a call, and the core last written tells a move. Its fast and slow paths are one function, tried with interrupts off, then on.
- A section's address near 2^64 would wrap to a low one once its fields' offset is added, so it is checked before; a unit test holds it there.
- A lone program is never preempted (no timer without a second thread), so the boot test runs a kernel thread that wants its core.
- The slice extension (5 us more for a lock's holder) waits for `clone`: one thread has nobody to keep waiting.
- glibc's hello world now lacks only `readlinkat` and `fstat`, musl's `ioctl`: all three ask about files, phase 5.
- Planted bugs: 32 of 32 caught by the unit tests, 3 of 3 by `boot-elf-test`.

### `kpti-tables`: page-table isolation, stage 1, the second table (Dec 8, 2026)

- The plan put the no-execute safety net in this stage, but programs still run on the kernel's table, so it would have stopped every one: it comes with the switch.
- The doorway got a top-level slot of its own, as Linux's `cpu_entry_area`, rather than the kernel's own addresses: once the tables are loaded from there, `sgdt` on a CPU without UMIP (the test laptop's) no longer gives away where the direct map is.
- Linux draws each core's place until no two are the same; here each core draws within its own share of the slot, so none can be.
- Linux fills both top-level tables under a lock. Ours hooks tables without one, so a program could have run before the hooking core filled the user's entry; every walk that finds it missing now fills it.
- The boot counts every kernel page in a program's table instead of looking for a few that should be missing, so one page too many is a panic. 25 pages on two cores.
- In a section of its own the `syscall` entry landed on an odd address; it is aligned to 16 bytes now, 4 before.
- Planted bugs: 27 of 27 caught by the unit tests, 2 of 2 by the boot's check.

### `kpti-switch`: page-table isolation, stage 2, the switch (Dec 8, 2026)

- The entries are assembled a second time from the same files rather than patched at boot, as Linux's: CPUs without Meltdown run the first set, which has no switch in it.
- The kernel's own top-level table had to move to a multiple of 8 KiB. An NMI tells a program's table by CR3's bit 12, and the early allocator could have handed out a page with that bit set.
- Linux has the entry code in global pages; ours is not. The kernel's table may one day hold it in a 2 MiB page, and Intel CPUs of the laptop's age can raise a machine check when the TLB holds both sizes for one instruction address. To be measured with PCID.
- With isolation a program's read of kernel memory was logged as `error 4`, not mapped, where Linux always says 5: its `sanitize_error_code` was missing.
- The NMI test first counted NMIs anywhere in the entry code; two planted bugs passed, as none came on the program's table. Counted at the exact places, one still passed: the next NMI, already waiting, left by a correct exit and hid it. A 20 us gap between NMIs showed the bug, and took 1387 NMIs instead of 22673.
- A hardware breakpoint on the `syscall` entry's first instruction tests the #DB path, which nothing else reaches at such a moment.
- Planted bugs: 11 of 11 caught by the unit tests, 11 of 11 by the boot tests.

### `kpti-pcid`: page-table isolation, stage 3, PCID (Dec 8, 2026)

- The plan had a third copy of the entry code, for isolation with PCID. Instead the one isolated copy reads words that differ, so QEMU, which has no PCID, runs the very instructions the laptop will.
- The way out takes a ready CR3 value from the core's data: no CR3 read, no branch, where Linux has both.
- A bug from before: a space's generation was raised after the flush, so a thread moved to another core in between could go on there with an old entry. Linux raises it first. The kernel's own flush had the same gap, with preemption left on.
- A freed kernel table was flushed by one `invlpg`, as Linux's, which with PCID reaches only the loaded number's cached pointers to tables. The whole TLB is flushed there now.
- The boot core sets up `syscall` before PCID is decided, so its switches would have gone on flushing: right, only slow, and invisible in QEMU. Found by reading the boot's order.
- Bochs accepts PCID but flushes all the same, so it would hide the bugs that matter.
- A boot line of its own for PCID scrolled the first line `boot-screen-large-test` looks for off its 45 rows; PCID is named on the page tables' line instead. The next boot line added will do the same.
- Planted bugs: 25 of 26 caught by the unit tests, the last a condition never needed, removed; 13 of 13 by the boot tests.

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
