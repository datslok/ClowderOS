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
| This file | Phase 4 from a space's regions on |

---

## Phase 4: Processes and system calls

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

### `madvise`: mprotect, madvise and mremap stage 2, `madvise` (Dec 8, 2026)

- Followed Linux v6.12's `do_madvise`, `madvise_walk_vmas`, `madvise_vma_behavior` and `madvise_populate`, read in source.
- The plan had missed shared memory: Linux's `MADV_DONTNEED` loses nothing there, as a file holds the pages too. Ours would have wiped it, so regions now remember `MAP_SHARED` and the pages stay.
- `MAP_DROPPABLE` is remembered too, as Linux refuses some advice there; its flag is bit 40, so the region flags became 64 bits.
- Shared regions no longer carry `VM_ACCOUNT`, as Linux's do not: `mprotect` neither charges nor uncharges them.
- Dropping pages is the unmap's gather with every table kept; the flag advice is `addressSpaceProtect`, which now skips the page walk when the access stays the same.
- `mprotect`'s test helpers moved to `tests/region_pages_helpers.h`, shared with `madvise`'s.
- Planted bugs: 34 of 35 caught by the unit tests at first, then the last (a hole below a region without the right must be `-ENOMEM`, not `-EINVAL`); 4 of 4 by `boot-elf-test`.

### `mremap`: mprotect, madvise and mremap stage 3, `mremap` (Dec 8, 2026)

- Followed Linux v6.12's `sys_mremap`, `mremap_to`, `vma_to_resize`, `move_vma` and `move_page_tables`, read in source.
- Linux's search rarely gives an address where tables can move whole, so a large block's is picked for it: 512 times fewer entries. Transparent huge pages will need the same, or be split by a move.
- The tables are made before anything moves, so a replaced range must keep its own until the move is done: freed first, they would have to be had again, and that could fail. An empty table in the way changes places with the moved one.
- The old range leaves the regions before the new one joins: side by side they would merge, and the cut would need one record more.
- The plan had missed `MREMAP_DONTUNMAP` of shared memory: the old region must still show the pages, which waits for `fork` as duplicating does.
- Planted bugs: 46 of 47 caught by the unit tests, five after tests were sharpened; the last drops a guard whose work `pageTableRelease` also does. 5 of 5 by `boot-elf-test`.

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
