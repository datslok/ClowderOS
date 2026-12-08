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
| This file | Phase 4 from user mode on |

---

## Phase 4: Processes and system calls

### `user-mode` stage 1: address spaces (Dec 6, 2026)

- Research first (`docs/research/USER_MODE.md`), from Linux's master of Dec 2026 and FreeBSD: the `syscall` entry, its two returns, interrupts from user mode, address spaces, the vector registers. Four stages on the roadmap; KPTI (the test laptop has Meltdown) and per-CPU speculation defences got lines of their own.
- Address spaces sit in `mm/`, below the scheduler that switches them; `proc/` will build processes on them. A space is Linux's `mm_struct`'s page-table part: a root copying the kernel half, user pages, one reference count.
- The kernel half's top-level entries never change after boot, as Linux's: the vmalloc area's 64 are made at boot (256 KiB), the only region that grows.
- Tables in the user half now carry the user bit at every level, as the CPU wants it at each; a leaf without it stays the kernel's whatever the tables above say.
- Kernel threads borrow the loaded space; a core holds a reference to it, let go after the switch, never under the queue's lock.
- One count, not Linux's two: a dead process's space lives until its core loads another (one a core at most); the split, with the cores to flush, waits for `exit_group` and `munmap` (its own roadmap line).
- The table-page count became atomic: spaces make and free tables on every core.
- A trace mistake: the first space test expected 2 references while the thread ran, but `runQueueAdd` preempts the idle thread at once, before the test let go of its own; the tests now add with preemption held.
- Planted bugs: 28 of 28 caught; the boot's `test-spaces` passed on its first run.

### `user-mode` stage 2: the `syscall` entry and the way back (Dec 6, 2026)

- The entry builds the interrupt stubs' frame, the number in the error code's slot, so everything returning to user mode reads one layout; the registers' macros moved to `arch/asm.h`, shared by the three assembly files.
- The kernel is position-independent, so an absolute `%gs:name` cannot link; Linux's own `PER_CPU_VAR` is `%gs:name(%rip)`, which fits our GS base (the copy's distance from the template) exactly.
- Every thread's stack now keeps 176 bytes at its top for the user frame, Linux's `task_pt_regs`, else a new user thread's first frames would lie under the frame it writes.
- Numbers and names generated from Linux's table at v7.4-rc5; the generator was a scratchpad script, the files carry their source. Holes go 337 to 423.
- `syscall/` is the top layer: the dispatch's glue, the work before returning, and user threads live there; the pure dispatch is unit-tested, the glue left out of the tests as `sched/`'s is, and the tests define the dispatch the entry's assembly calls.
- Interrupts in user mode wait for stage 3: one arriving there would run the kernel on the user's GS. The boot's program runs with interrupts off until then.
- A `.c` and a `.S` of one name make one object, so the boot's user programs are `user_programs.S`.
- Planted bugs: 24 of 25 first; dropping the table's last slot was missed, so a test puts a handler there. Two planted in the entry's assembly by hand (no user stack on `sysret`, a register lost) failed `boot-user-test` as they should.
- `boot-user-test` passed on its first boot.

### `user-mode` stage 3: interrupts and faults from user mode (Dec 6, 2026)

- The common path tests the saved CS: from user mode `swapgs`, LFENCE, CLAC, registers cleared, an IST frame copied to the thread's stack, then out by the `syscall` entry's `iret`; from the kernel #DB, #DF and #MC save, set and restore GS's base, as does the NMI's kernel path.
- Each core's GS base sits in its IST stacks' top word, FreeBSD's way, not Linux's RDPID (missing on the laptop's Kaby Lake) or GDT limit; the base is set by MSR, as FSGSBASE waits for `arch_prctl`. The LFENCE is on every CPU; choosing per CPU waits for the speculation defences' line.
- A fault in user code notes Linux's signal on the thread and logs Linux's line; the thread dies on its way out, Linux's `get_signal` order, so it never exits from inside an exception.
- An NMI backtrace of user code would have walked user memory from its `rbp` under SMAP; it now prints the registers only, as Linux's `show_regs`.
- The test's first kernel read hard-coded `0xffffffff80000000`: KASLR had moved the kernel, so error 4 (not present) came instead of 5; the kernel now hands the program a data word's address.
- A skipped IST frame copy went unnoticed by a dying thread, so every return to user mode checks the frame's place, Linux's DEBUG_ENTRY check, always on (one compare).
- Planted bugs: 13 of 13 unit ones (signals and lines), after 4 first matched nothing (the formatter had re-laid the table); by hand in the assembly, the frame copy skipped, either `swapgs` dropped and the NMI's GS word misread each failed a boot test.

### `user-mode` stage 4: the vector registers (Dec 6, 2026)

- Linux's lazy scheme: a user thread's registers saved as a switch takes it off a core, loaded on its way back to user mode unless the core still holds them (its last area and core match), so threads switching only with kernel threads load nothing.
- Five methods in Linux's order of preference, as QEMU's default CPU has only FXSAVE, its `max` XSAVEOPT, and both target machines XSAVES; the compacted format thus runs only on real hardware so far.
- XCR0 takes x87, SSE, AVX and AVX-512 where present; protection keys and AMX got their own roadmap line.
- A trace mistake again: the switch test first expected a save at a lone thread's yield, which keeps the core (`docs/MISTAKES.md`, now at 6).
- The two-thread boot check first used plain yields and missed an emptied save hook: a yield may pick the yielder again, so the threads rarely alternated. Two threads of one space now pass a turn through a shared page, so every turn follows a switch; a failing thread sets the turn to stop, so both exit codes show.
- Planted bugs: 21 of 21 unit ones; by hand, the save hook emptied and the load skipped each failed `boot-user-test`, the first only after the turns.

### `elf-check`: ELF loading stage 1, the headers checked (Dec 6, 2026)

- Research first (`docs/research/ELF.md`): Linux v6.12's `binfmt_elf.c` and `exec.c`, FreeBSD, Managarm, Asterinas, Haiku, read by two agents. Three stages on the roadmap, and two lines for later: pages mapped from the page cache, and dynamic programs with the vDSO.
- Asterinas's split: a pure check of the header and the program headers into a plan, apart from mapping, so 17 Windows tests feed it made-up files.
- Linux's errors where Linux refuses; stricter where the file is untrusted and no real program differs: file parts inside the file (copied, not mapped), segments sorted and on no shared page, alignment at most 1 GiB (FreeBSD's), `PT_INTERP` refused until dynamic programs.
- `lib/bytes.h` gained stores; the symbol reader dropped its own byte-at-a-time loads for the shared ones.
- Planted bugs: 27 of 27, after one missed (two segments sharing a page but no bytes, which no test tried; one added) and three matched nothing (the formatter had re-laid the header check).

### `elf-stack`: ELF loading stage 2, the initial stack (Dec 6, 2026)

- Built in a kernel buffer by a pure function, Managarm's way, rather than written into user pages: the caller gives the random bytes and shift, so 9 Windows tests check Linux's layout byte for byte, traced by hand from v6.12's `exec.c` and `binfmt_elf.c`.
- The first run caught a real bug: the bytes skipped by the random shift were left stale, which would have handed the program old kernel bytes. One function now moves the stack down, aligns it and zeroes everything it passes.
- The count check against `MAX_ARG_STRINGS` turned out to matter for another reason: a count of 2^61 makes the pointers' bytes wrap to 0. A test now tries it.
- The symbol reader's unbounded `nameLength` became a bounded `textLength`, shared by both readers.
- Planted bugs: 23 of 23; the count check's removal was caught by a crash, the wrapped count walking off the array.

### `elf-load`: ELF loading stage 3, a program loaded and run (Dec 6, 2026)

- A Linux program built by Clang, handed over by Limine as a module, loaded by `src/proc/exec.c` and run on CPU 1: as a static program and as a static-pie, each checking 17 things about how it was started, then `exit`. Passed on its second boot; the first failed check 2, the flags, because the program read them after its own `or`s had set ZF and PF.
- Linux's layout read in v6.12's source: two random moves for the stack top (16 GiB of pages, then `arch_align_stack` under a page), mmap's base below a gap that counts the stack's randomization, a static-pie under it by Linux's top-down search, `ELF_ET_DYN_BASE`'s break for a static-pie. Expected values computed by a script running Linux's formulas; it still took my wrong inputs twice (a span not page-rounded, a bss end not rounded up), caught by tracing and by the first run.
- Built before mapped: the headers, the layout and the stack (`elfStackMeasure`, new, sizes the buffer) are settled before any page is taken, so `-E2BIG` and bad files cost nothing.
- Linux maps whole file pages, so a page around a segment shows the file's neighbouring bytes; ours copies the same, zeroing only after a file part with a bss (`padzero`).
- `addressSpaceCopyIn` writes through the kernel's view, so code pages are never writable to the program; it refuses the kernel's half, which every space's tables share.
- The static-pie first had one relocation: a GOT entry for `_start`, declared extern. Hidden symbols removed it; no loader applies relocations, as on Linux, where libc does.
- Not yet: the stack grown on fault (a new roadmap line), `AT_MINSIGSTKSZ` from the signal frame (with signals), `AT_HWCAP2`'s FSGSBASE bit (with `arch_prctl`).
- Test helpers for fake spaces and the made-up program moved into shared files, as the loader's tests needed both.
- Planted bugs: 32 of 32 in the unit tests, after 4 missed: the static-pie's 64 KiB floor checked twice (one check dropped), copy-in's user-page and range checks reached by no test, padzero's clearing where the file ended with the segment anyway (tests added). By hand, a wrong `AT_HWCAP` failed the program's check 12 and an ignored `norandmaps` failed `boot-elf-norandmaps-test`.

### `user-copy`: hello world stage 1, copies from user memory (Dec 6, 2026)

- `copyFromUser` as Linux v6.12's `copy_from_user`: the range check (`__access_ok`, the end at most `USER_PTR_MAX`, 2^47 - 4096 - 1), an LFENCE, one `rep movsb` between STAC and CLAC, the bytes left zeroed. Linux's x86-64 masks the pointer instead of fencing; kept the fence, which leans on nothing about the address space's top, until measured.
- The exception table as Linux's: 32-bit offsets from each field, so the sliding loader fixes nothing; gathered into the data read-only after init and sorted at boot by `lib/sort` after making offsets relative to each entry's place.
- `exceptionsFixup` refuses Linux's two cases before searching: a reserved-bit fault, and SMAP refusing an access with AC clear.
- Boot test: a kernel thread in a program's space copies from a mapped page, across into an unmapped one (8 of 16 bytes, a real fault fixed up), from an unmapped page and from the kernel. With the table emptied by hand it oopsed at `copyUserGeneric+0xf`; `boot-user-max-test` runs it with SMAP on.
- The first unit tests failed on Windows only: tables on the stack lay over 2 GiB from the code their 32-bit offsets point at; made static, as the kernel image's are.
- Planted bugs: 17 of 17 caught, after 1 missed: the fixup field's own place added before the sort and taken off after cancelled, so it was dropped from the code.
- `boot-threads-test`'s `test-preempt` (turns in 50 ms of host time) failed once in the suite with 2 and 1 turns of 3; it passed 4 of 4 alone and in the next suite: QEMU starved, not this branch.

### `hello`: hello world stage 2, `write` and `exit_group` (Dec 6, 2026)

- The first Linux program to print: `tests/programs/hello.c`, built by Clang without a libc, writes `Hello, world!` through `write` to fd 1 and ends by `exit_group`; `boot-elf-test` finds it on the serial log.
- `write` follows Linux v6.12's `ksys_write`, `vfs_write` and the tty's `iterate_tty_write`: -EBADF before -EFAULT, `MAX_RW_COUNT`, 2048-byte chunks, a fault after a whole chunk returning that chunk's bytes. Fds 0-2 all write, as Linux's init has `/dev/console` read-write on each.
- The bytes go to the log's consoles by a new `logWriteText`, which takes the consoles as a line does, so a program's text and the kernel's lines never split each other; not kept in the ring, as a tty's output is not in dmesg.
- `exit_group` is `exit` until `clone` exists: a program cannot make a second thread yet. `start.S` now ends programs by `exit_group`, as glibc's `_exit`.
- The tty's partial write can only be seen with a real fault, so the boot test drives `ttyWriteFromUser` with a sink of its own over a mapped page's end; a planted `return -EFAULT` panicked it.
- Planted bugs: 19 of 19 caught, after one missed: 2047-byte chunks also give three pieces for 5000 bytes, so the test now checks each piece's length.

### `regions`: stack growth stage 1, a space's regions (Dec 6, 2026)

- Research first (`docs/research/FAULTS.md`): Linux v6.12's fault path, maple tree, per-region locks and stack growth, and FreeBSD, Haiku, Asterinas and Managarm. Only Linux and FreeBSD grow stacks; Haiku and Asterinas map a fixed stack and fill it on touch.
- Regions in our augmented red-black tree, not the maple tree: its gain is lookups without the lock, which needs RCU and threads sharing a space, neither here yet. A roadmap item replaces it then. The largest gap below each node waits for `mmap`, its only user.
- They live in `mm/` beside the page tables, not in `proc/` as the layout first planned: the space frees them, and the fault that reads them is the memory system's, as Linux's `mm/memory.c`.
- Exec records the stack (growing down) and each segment, a `PROT_NONE` one too, so nothing is placed over it, as Linux keeps its VMA. Pages are still mapped at load; stage 2 maps them on fault.
- The first free walk went `rbNext` through records already freed; seen on rereading, before any run. Freed children first now, and the fake poisons freed records so a test sees such a walk.
- Planted bugs: 12 of 13 caught. Missed: the lookup not stopping at a region's first byte, which only walks further left and returns the same region, a speed difference no test can see.

### `fault`: stack growth stage 2, the page fault (Dec 6, 2026)

- `addressSpaceFault` follows Linux v6.12's `do_user_addr_fault`, `access_error`, `expand_downwards` and `do_anonymous_page`, read in source: the zero page on reads, a page on writes, the zero page swapped for a zeroed one on a later write, the stack grown under `RLIMIT_STACK`, `stack_guard_gap` and `mmap_min_addr`. Linux's `fault.c` never looks at the stack pointer, so neither does ours.
- Exec now maps only the pages holding file bytes and the stack's contents: a load of the made-up test program takes 11 pages instead of 16 (bss and 128 KiB of stack room left to faults).
- A copy from user memory tries the fault before the exception table, as Linux; the hook sits in `irq/` and its handler in `syscall/`, which knows the thread's space, so the layers keep their order. The page-fault bits moved from `irq/exceptions.c` to `arch/paging.h` so `mm/` reads them too.
- The plan missed one case, found while writing: a core that kept a space loaded while running kernel threads could keep the zero page's read-only entry after a fault elsewhere swapped it. Linux's `tlb_gen` answers it: the space counts such changes, a core switching back reloads CR3 if the count moved. Threads sharing a space on several cores will need the change sent to them, a roadmap item with `clone`.
- Out of memory in a fault kills the user thread (`SIGKILL`) until an OOM killer exists; Linux's would pick its victim by `oom_score`. A roadmap item.
- `mmap_min_addr` is a sysctl in Linux, set on the command line as `sysctl.vm.mmap_min_addr=` since 5.8; that dotted name is the setting's, and a test sets it. 64 KiB by default, as the distributions ship, not Linux's 4 KiB.
- The boot test's program first ran its recursion as a loop: Clang turned `deeper(depth + 1) + frame[1]` into one, so the stack never passed 8 MiB. Each frame is now handed down and read after the call.
- Planted bugs: 32 of 32 caught in unit tests (the fault 20, the switch 3, exec 3, the hook 4, the settings 2), and one by hand in the boot test: kernel-mode faults not handled, which failed `lazy_memory`'s copy check.

### `mmap-lock`: stack growth stage 3, Linux's `mmap_lock` (Dec 6, 2026)

- The lock is Linux v6.12's rwsem, read in source (`kernel/locking/rwsem.c`): its count word and bits, the reader fast path of one `lock xadd`, new readers queued behind a waiting writer, phase-fair reader wakes up to 256, the grant before the wake, the 4 ms handoff, downgrade. Linux's writers' optimistic spinning is left for when threads share a space and it can be measured, and killable waits for signals: two roadmap lines.
- The lock's state sits in `arch/rwsem.h`, beside the spinlock, because `mm/` holds it and sits below the scheduler that sleeps; the operations are in `sched/`. Linux's reader-owner hint is replaced by what it tells: more than one reader counted and no writer.
- The fault is split as Linux's `lock_mm_and_find_vma`: `addressSpaceFault` under the read lock answers `FAULT_GROW_STACK` below a stack, and the caller (`syscall/fault.c`) lets go, takes the write lock, looks up again, grows, downgrades and faults again. Linux 6.12 has no upgrade in place either.
- The fault now runs with interrupts on, refused where nothing may sleep (preemption off, interrupts off where it struck), as Linux's `faulthandler_disabled`; a kernel fault without an exception table entry never waits for the lock (`get_mmap_lock_carefully`), so a bug under the write lock oopses instead of hanging.
- Exec does not take the lock on the space it builds: no other thread can reach it, and Linux takes it there only for lockdep, which we do not have.
- Two faults on one page under the read lock will need Linux's page-table lock once `clone` lets threads share a space: a roadmap line.
- Planted bugs: 23 of 25 caught in unit tests (the lock 14 of 16, the fault 9 of 9). Not caught: an unlock waking an empty queue (only slower), and the reader-side handoff, which needs a writer to take the lock on another core between an unlock and its wake.

### `unmap`: brk, mmap and arch_prctl stage 1, regions merged, searched and unmapped (Dec 6, 2026)

- Read in Linux v6.12's source first: `brk`, `do_mmap`, `unmapped_area_topdown` and `do_brk_flags` (`mm/mmap.c`), `do_vmi_munmap` and its `map_count` check (`mm/vma.c`), x86's search and its bottom-up fallback (`sys_x86_64.c`), `do_arch_prctl_64`, the overcommit guess (`mm/util.c`). The plan for all four stages is on `ROADMAP.md`.
- The gap search is the one Linux had before the maple tree (4.20's `rb_subtree_gap`), FreeBSD's `max_free` too: each region keeps its gap and its subtree's largest, so a search skips full subtrees. The tree already took such values for the vmalloc area; its walk up became `rbPropagate`, shared by both.
- The search is a recursion, own gap between the subtrees, pruned by the largest gap and the limits, checked against a walk of every gap over 400 random adds and unmaps; Linux's climbs with gotos to the same answers. A stack's guard gap is part of the gap, so no retry is needed as in 6.12's.
- Regions merge with a neighbour of the same flags, as `vma_merge`, so `/proc/self/maps` and the 65530 limit see what Linux's would. One older test expected four regions where Linux has one.
- Unmapping frees tables only between the regions left (Linux's floor and ceiling), walking a freed table whole so nothing outside a region can leak. Pages and tables are gathered and freed only after the flush, as `mmu_gather`; past 16 entries the batch is a borrowed page, so a large unmap flushes once in 512 entries, not once in 16.
- Cores that kept the space loaded flush by the generation before running it again; with `clone`, cores running it need the flush at once, on the `mm_cpumask` line.
- `pageTableFreeUserHalf` is now `pageTableRelease` over the whole user half: one walk, not two.
- Planted bugs: 23 caught of 25. Missed: a `>=` made `>` in a prune, which no input tells apart (a left subtree's gaps end below the region's `previousEnd`), so a real prune bug was planted instead and caught; and the table floor, which the test reached only from below, so it now unmaps a region above one sharing its table.

### `mmap`: brk, mmap and arch_prctl stage 2, `mmap` and `munmap` (Dec 6, 2026)

- Followed Linux v6.12's `ksys_mmap_pgoff`, `do_mmap`, `__get_unmapped_area`, `mmap_region`, `arch_get_unmapped_area_topdown`, `__vm_enough_memory` and `__mm_populate` check by check, in their order, so each error code is the one Linux gives first.
- The whole call is in `mm/mmap.c` without a lock, tested on fake spaces; `syscall/mmap.c` only takes `mmap_lock`, and populates under the read lock as `mm_populate`. The random word and the RAM's size come through the space's memory hooks, so the handlers build in the Windows tests too (the call table is checked there).
- `MAP_FIXED` reserves the new region's record before unmapping, so it never leaves a hole on failure; Linux 6.12 needs `vms_abort_munmap_vmas` to undo instead.
- The loader now sets `mmap_legacy_base` (a third of user space plus the same shift) for the bottom-up fallback, and `PF_RANDOMIZE` for `MAP_32BIT`'s random start.
- Below `mmap_min_addr`, `MAP_FIXED` is `-EPERM`, as for a program without `CAP_SYS_RAWIO`: the safe side until credentials. `MAP_HUGETLB` answers as Linux with an empty pool (`-ENOMEM`), anonymous `MAP_SHARED_VALIDATE` `-EINVAL` as Linux.
- Left for later, each a roadmap line: transparent huge pages' 2 MiB alignment, the huge page pool, the other overcommit modes, `mlock`, the rlimits, capabilities.
- The test programs' `syscall` wrappers moved to one header (`tests/programs/syscalls.h`), used by `hello`, `lazy_memory` and `mmap_check`.
- Planted bugs: 41 of 50 caught at first, then all 10 of a second round. Six misses were tests too weak, now strengthened: `MAP_FIXED` with a wrapping length, one too long (read-write, so the overcommit check refused it first), one off a page, `MAP_FIXED_NOREPLACE` over a region starting inside the range, the record reserved before unmapping, a record leaked on a merge. Three were checks no input tells apart (populate skipping `PROT_NONE`, `munmap`'s own range checks), removed as the fault and `addressSpaceUnmap` already refuse the same.

### `brk`: brk, mmap and arch_prctl stage 3, `brk` (Dec 6, 2026)

- Followed Linux v6.12's `sys_brk`, `check_brk_limits` and `do_brk_flags`. Every refusal answers the same (the old break), so their order cannot show; each is still Linux's check.
- Without `CONFIG_COMPAT_BRK` (read in v6.12's `mm/Kconfig`: on by Linux's own default, but "N is usually a safe choice" since 2000): the floor is `startBrk`, never the end of data, as our loader randomizes the break.
- The heap keeps its own region, as 6.12's `vma_prev_limit` lets it expand only itself: a join floor on `addressSpaceAddRegionAbove`. Without it, under `norandmaps` the heap would merge with the bss, and the region count and `/proc/self/maps` would differ from Linux's.
- `mmap`'s address check and overcommit guess became `mmapCheckAddress` and `mmapEnoughMemory`, shared with `brk`; the check gained `__get_unmapped_area`'s `len > TASK_SIZE`, for a break whose page rounding wraps to 0.
- Page rounding was copied in `mm/mmap.c`, `proc/exec.c` and `init/memory.c`: now one `pageUp` and `pageDown` in `arch/page.h`.
- Planted bugs: 12 of 15 caught at first. Two were weak plants or tests, now caught: a shrink with a region above the old break but none in the range, and the address check dropped whole. One wasn't caught: `mmapCheckAddress`'s new length guard, as the region layer refuses the same ranges. It stays, being Linux's. The boot test fails at its first check without `brk` in the call table.

### `arch-prctl`: brk, mmap and arch_prctl stage 4, `arch_prctl` (Dec 8, 2026)

- Followed Linux v6.12's `do_arch_prctl_64`, `save_fsgs`, `x86_fsgsbase_load` and `asm_load_gs_index` (`process_64.c`, `entry_64.S`).
- The selectors in DS, ES, FS and GS are kept a thread too, which the roadmap line did not name: a program can load them, and they would have leaked into the next thread on the core.
- Kernel threads skip the save and the load, where Linux does both at every switch: the kernel uses none of these registers.
- Without FSGSBASE the bases go by MSR at each switch, not by Linux's guess from the selector: only CPUs from before 2012 pay for it.
- The entries needed no change for a kernel address in a program's GS: they never judged GS by its value.
- `copyToUser` is the first copy out to a program, with the LFENCE Linux's `copy_to_user` lacks, against speculative stores.
- The FPU boot test's turn-taking became macros and one function, shared with the segment registers' test.
- Planted bugs: 13 of 13 in the unit tests, 13 of 14 by boot tests. The miss was setting CR4's bit on each other core: the trampoline already gives them the boot core's CR4, so that code was removed.

### `mprotect`: mprotect, madvise and mremap stage 1, `mprotect` (Dec 8, 2026)

- The research and the choices: `docs/research/MPROTECT.md`. A static glibc program calls `mprotect` at startup.
- `PROT_NONE` pages stay in the tables as Linux's not-present, flipped entries, as nothing else of ours remembers a page.
- `VM_ACCOUNT`, `VM_NORESERVE` and a "written" mark joined the regions: without them, a region larger than RAM after merging, made read-only and back, would be refused where Linux allows it.
- All or nothing at the region limit; Linux may leave a region split, which only its count shows.
- The tests' region checks moved to `tests/address_space_helpers.c`, shared by four files.
- Planted bugs: 34 of 34 in the unit tests, 3 of 3 by `boot-elf-test` (no flush, a writable zero page, no call).
