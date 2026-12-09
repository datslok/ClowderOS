# System calls and user mode

Covers: `src/arch/syscall.c`, `src/arch/syscall.h`, `src/arch/syscall_entry.S`, `src/arch/asm.h`, `src/syscall/`, `src/irq/user_fault.c`, `src/irq/user_fault.h`, `src/init/user_tests.c`, `src/init/user_tests.h`, `src/init/user_programs.S`

How a program's code runs in ring 3 and calls the kernel with `syscall`, and the two ways back. Why each choice: `docs/research/USER_MODE.md`. The address spaces it runs in: `address-spaces.md`; the GDT and the frame interrupts build: `interrupts.md`.

## Each core's MSRs

`syscallStartCore`, at each core's start beside its exception setup, writes what Linux's `syscall_init` does:

- **EFER's syscall bit;** `STAR` 0x0023001000000000: the kernel's code 0x10 for `syscall`, the base 0x23 for `sysret`, which takes CS 0x33 and SS 0x2b from it (the GDT's user data between its two user codes, `interrupts.md`).
- **`LSTAR`** the 64-bit entry; **`CSTAR`**, on CPUs other than Intel's, a 32-bit entry answering -ENOSYS straight back (Linux's `entry_SYSCALL32_ignore`), until 32-bit programs run; Intel has no 32-bit `syscall`. **sysenter's** code segment 0, so a 32-bit program's sysenter faults whatever the firmware left there.
- **The mask** 0x257fd5, Linux's: CF PF AF ZF SF TF IF DF OF IOPL NT RF AC ID cleared on entry, so the entry starts with interrupts off and AC clear (SMAP in force).
- **The core's TSS** is noted, whose RSP0 each switch writes.

## The entry

`syscallEntry` (`arch/syscall_entry.S`), Linux's `entry_SYSCALL_64` in our own words:

- **`swapgs`,** the user's stack pointer kept in a per-core word, the running thread's stack top loaded. Per-core words are read `%gs:name(%rip)`, Linux's `PER_CPU_VAR`: the kernel is position-independent, and GS's base is the core's copy's distance from the template (`per-core.md`), so the template's address taken relative to RIP lands on the copy.
- **The frame is an interrupt's** (`struct InterruptFrame`, Linux's `pt_regs` order): SS 0x2b, the user's RSP, R11 as RFLAGS, CS 0x33, RCX as RIP; the call's number where an exception's error code goes (Linux's `orig_ax`), the vector slot all ones (`SYSCALL_FRAME_VECTOR`); the registers, RAX's slot -ENOSYS; then every register cleared (Linux's `CLEAR_REGS`). One layout for everything that returns to user mode.
- **`syscallDispatch(frame, number)`,** the number sign-extended from 32 bits as Linux reads it, interrupts off; it turns them on for the call. Its answer picks the way back.
- **`sysret`** only under Linux's checks (`syscallCanSysret`): RCX and R11 still RIP and RFLAGS, CS and SS STAR's, RIP below `USER_SPACE_END` (Intel's `sysret` to a non-canonical address faults in the kernel on the user's stack), neither RF nor TF set. The registers popped, the user's stack, `swapgs`, `sysretq`. On older Intel CPUs both ways out first turn IBRS off, as the entry turned it on (`speculation.md`).
- **`iret`** otherwise, and for a new thread (`syscallReturnToUser`): the registers popped, a check that the frame returns to ring 3 (else `ud2`, Linux's too), `swapgs`, `iretq`.
- **Stacks:** each thread's stack keeps the frame's 176 bytes at its top, its kernel stack starting below (`threadUserFrame`, Linux's `task_pt_regs`), so an entry's frame lands on the room kept. At each switch the next thread's stack top goes to the per-core word and the TSS's RSP0 (`syscallSetStack`, as FreeBSD writes RSP0).
- **With page-table isolation** a second set of entries and exits switches tables and uses Linux's trampoline stack: `docs/architecture/pti.md`.

## The calls

`syscall/`: Linux's numbers, a table of handlers, the dispatch. Tests: `tests/syscall_test.c`.

- **Numbers and names** (`syscall/numbers.h`, `names.c`) are generated from Linux's `syscall_64.tbl` at v7.4-rc5, its common and 64 entries: 473 numbers, 386 names, `SYS_<name>` (glibc's spelling of Linux's `__NR_<name>`).
- **The table** (`syscall/table.c`): one line a call, `[SYS_exit] = sysExit`; handlers read their arguments from the frame (`syscallArgument`: RDI, RSI, RDX, R10, R8, R9) and return a value or a negative error code for RAX.
- **`syscallRun`,** Linux's `do_syscall_x64`: the number compared unsigned against the table, then clamped (`indexNospec`, Linux's `array_index_nospec`: `cmp` and `sbb`, no branch to mispredict); no handler is -ENOSYS (Linux's `sys_ni_syscall`); past the table -ENOSYS, but -1 leaves RAX as the entry set it, Linux's "historical bogosity".
- **Unknown calls are logged,** where Linux logs nothing: `<thread>: system call <n> (<Linux's name, or no such call>) not implemented`, rate-limited as `printk_ratelimited`, its lock tried, never waited on. A program's first missing call is what to build next.
- **Answered so far:** `write` (1) and `writev` (20), `getcpu` (309), `getrandom` (318) and `set_robust_list` (273), below; `getpid` (39), `getppid` (110), `gettid` (186), `set_tid_address` (218), `getrlimit` (97), `setrlimit` (160) and `prlimit64` (302) (`processes.md`); `rseq` (334) (`rseq.md`); `gettimeofday` (96), `getrusage` (98), `times` (100), `time` (201), `clock_gettime` (228) and `clock_getres` (229) (`clock-calls.md`); `mmap` (9), `mprotect` (10), `munmap` (11), `mremap` (25), `madvise` (28), `mlock` (149), `munlock` (150), `mlockall` (151), `munlockall` (152) and `mlock2` (325), anonymous memory, and `brk` (12), the heap (`mmap.md`); `arch_prctl` (158), FS's and GS's bases (`segments.md`); `prctl` (157), the speculation controls (`between-programs.md`); `exit` (60), the thread ending with the status's low 8 bits in bits 8-15 of its exit code (Linux's `do_exit`); `exit_group` (231), the same, as a program has one thread until `clone`; `sched_yield` (24), 0.
- **`write` until files exist** (`syscall/write.c`, Linux v6.12's `ksys_write`, `vfs_write`, `iterate_tty_write`): fds 0, 1 and 2 are the console, as Linux's init gets `/dev/console` read-write dup'd twice (`console_on_rootfs`); the fd is Linux's `unsigned int`. In Linux's order: another fd -EBADF; a range not all in user space -EFAULT; the count capped at `MAX_RW_COUNT` (0x7ffff000). Then 2048 bytes at a time (the tty's chunk, on the kernel stack) copied in and sent to the log's consoles by `logWriteText` (`log.md`), through the iterator `writev` uses: a fault in the first chunk is -EFAULT, a later one returns the bytes before it. Until a sleeping lock, two threads' writes may interleave a chunk at a time (Linux holds the tty's lock for the whole write); the signal check between chunks waits for signals. No `\n` to `\r\n` until the tty's settings exist.
- **`writev`** (`syscall/iovec.c`, Linux v6.12's `import_iovec`, `copy_from_iter`): every segment copied in and checked before a byte is written, up to 8 on the kernel stack, up to 1024 in `kmalloc`'s memory. `-EINVAL` past 1024 or for a length past a signed size, `-EFAULT` outside user space, the sum cut at `MAX_RW_COUNT`. The tty's chunks span segments, so a fault in the first 2048 bytes writes nothing.
- **`getcpu`** (`syscall/getcpu.c`): the core's number, and node 0, as the kernel knows one. Programs mostly ask the vDSO (`vdso.md`), as for random bytes.
- **`getrandom`** (`syscall/getrandom.c`, Linux v6.12's `get_random_bytes_user`): one key from the core's generator (`random.md`), interrupts off for that draw alone; up to 32 bytes the key is the answer, past that the call's own ChaCha20 stream under it. It never waits: the generator is seeded before any program runs.
- **`set_robust_list`** (`syscall/futex.c`) keeps the list's address on the thread; its exit walks it once futexes exist (`ROADMAP.md`).
- **Before every return** (`syscallExitToUser`, Linux's `exit_to_user_mode_loop`): while a reschedule is wanted, interrupts on and the scheduler run, then off and checked again; then a switched-out thread's `rseq` area (`rseq.md`), its vector registers (`fpu.md`), and last the TSC for its time in user mode (`clock-calls.md`).
- **A user thread** (`userThreadCreateOn`, Linux's `start_thread`): a new process's first (`processes.md`), bound to a core, in an address space, its frame at its stack's top: RIP, RSP, user segments, interrupts on, every register zero. Its first code in the kernel does the work above and leaves by `iret`.

**Cost:** a call is 22 pushes and their pops, 13 clears, two TSC reads, a compare, a table read and `sysret`; the switch writes two words more. Nothing when no program runs.

## Interrupts and faults from user mode

How the entries swap GS and keep the frame on the thread's stack: `interrupts.md` (the common path), `nmi.md` (the NMI's). Here, what follows.

- **Every return to user mode,** by a call or an interrupt, runs `syscallExitToUser`, which first checks the frame lies at its thread's stack top (Linux's DEBUG_ENTRY check, here always: one compare) and panics otherwise.
- **A page fault at a user address** goes first to `syscallPageFault` (`exceptionsSetPageFault`), which runs `faultUserMemory` (`syscall/fault.h`) in the thread's space with interrupts back on, where it may sleep (`address-spaces.md`). Out of memory, a user thread is marked to die by SIGKILL and `Out of memory: Killed process <id> (<name>)` logged, rate-limited; a kernel copy goes on to its fixup.
- **A fault in user code** that is not dealt with so (vectors 0-31 but #DF and #MC) goes to `syscallUserFault` through `exceptionsSetUserFault`, never the oops: Linux's signal for it (`irq/user_fault.h`: #DE and the math faults SIGFPE, #UD SIGILL, #DB and #BP SIGTRAP, #NP, #SS and #AC SIGBUS, the rest SIGSEGV) noted on the thread, and Linux's line logged, rate-limited: `<name>[<id>]: segfault at <address> ip <rip> sp <rsp> error <code> likely on CPU <n>` for a page fault, `<name>[<id>] trap <exception> ip:<rip> sp:<rsp> error:<code>` for the rest (no `trap ` for a general protection fault).
- **The thread dies on its way out,** as Linux's `get_signal` for a fatal signal without a handler: `syscallExitToUser` sees the signal, turns interrupts on and exits the thread, its exit code the signal's number (no core dump, as Linux's default `RLIMIT_CORE` 0). Real signals, with handlers, come in phase 5.
- **An NMI backtrace of user code** prints the registers only (Linux's `show_regs`), never walking user memory.

## At boot

`boot-user-test` (`test-user`, 2 CPUs) runs programs from `init/user_programs.S` on CPU 1, each copied onto a user page through the direct map:

- **System calls:** an unknown number and -1 are -ENOSYS and both logged, `sched_yield` is 0, every register a call keeps comes back, RCX holds the return address, the stack is unmoved; it exits with 0.
- **A spinner that never enters the kernel:** only the slice's timer, an interrupt from user mode, lets a kernel thread on its core run and release it; an NMI backtrace meanwhile shows it at `RIP: 0033:0x40000…`.
- **NMIs at a program making calls,** one after another until 5 have come at the `syscall` entry's first instruction, the user's GS still loaded; every call must still answer 0 and keep its stack.
- **Six faulting programs:** `ud2`, `cli`, a read of a kernel data word (its address in RDI: KASLR moves it), `int3`, `int1` (a #DB on its IST stack, moved to the thread's), 0 / 0; each ends by its signal, its line as Linux's.
