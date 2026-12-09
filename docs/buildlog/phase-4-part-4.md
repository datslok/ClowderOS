# Build log: phase 4, part 4

Part of [the build log](../BUILDLOG.md): phase 4 from what a libc calls on to page-table isolation: musl's and glibc's hello worlds, processes and IDs, a process's limits, restartable sequences, the second table, the switch, PCID. Numbers are as measured then.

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
