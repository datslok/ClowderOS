# The vDSO and the clocks

How a program reads the time, and how to spare it the system call. The vDSO is a small library the kernel places in every program's memory; its functions read a page the kernel keeps. Written Dec 8, 2026. [read] means read in the source named, [mem] from memory.

## Sources

- Linux master, `a881f0a88e12` (Dec 8, 2026): `lib/vdso/gettimeofday.c`, `getrandom.c`, `datastore.c`; `include/vdso/datapage.h`, `helpers.h`; `kernel/time/vsyscall.c`, `posix-timers.c`, `posix-cpu-timers.c`, `time.c`; `arch/x86/entry/vdso/`; `arch/x86/include/asm/vdso/gettimeofday.h`; `drivers/rtc/rtc-mc146818-lib.c`; `arch/x86/kernel/rtc.c`.
- musl's `src/internal/vdso.c`, `src/time/clock_gettime.c`, `arch/x86_64/syscall_arch.h`; glibc's `dl-vdso-setup.h`, `x86_64/sysdep.h`; Wine's `dlls/ntdll/unix/sync.c`.
- FreeBSD's `kern_sharedpage.c`, `linux_vdso_gtod.c`; LWN 980447 and 983186 on `getrandom`. Asterinas's vDSO was not found where looked for.

## What programs look for

| Who | Symbols, all version `LINUX_2.6` |
|---|---|
| musl | `__vdso_clock_gettime`, `__vdso_getcpu` |
| glibc | those, and `__vdso_gettimeofday`, `__vdso_time`, `__vdso_clock_getres`, `__vdso_getrandom` |

- **Found by** `AT_SYSINFO_EHDR`, then the program headers, the dynamic section, its hash table and version definitions [read, musl]. No section headers needed. A missing symbol means the system call.
- **Linux also exports** each name without `__vdso_`, SGX's entry, and since 2026 `__vdso_futex_robust_list64_try_unlock` and its 32-bit form; neither libc looks for the futex ones yet [read].
- **Wine** takes `CLOCK_REALTIME_COARSE` only when its resolution is 1 ms or finer [read].

## What Linux does

- **The data page** holds a sequence counter, the clock's mode, its last cycle count, multiplier and shift, and a base for each clock. The kernel rewrites it at each tick; a reader spins while the count is odd, and starts over when it changed.
- **Why each tick:** the multiply is 64 bits and overflows; past `max_cycles` a slow 128-bit path takes over.
- **Coarse clocks** are the base alone, no TSC read, so up to a tick old (4 ms at 250 Hz). `time()` reads the same base.
- **The mappings:** `[vvar]` (data, read-only for good), `[vvar_vclock]` (hypervisors' clocks), `[vdso]` (code, read and run; may be made writable, so a debugger's breakpoint gets a copy of the page). A moved `[vdso]` is followed by the kernel.
- **On the HPET** there is no mode for it, so every read is a system call.
- **`getcpu`:** RDPID, or LSL of a GDT segment whose limit holds the core and node.
- **`getrandom`:** ChaCha20 in the program, its key fetched again when the kernel's generation counter moves, state in `MAP_DROPPABLE` memory the libc maps; about 15 times faster for 4 bytes, by its author [read, LWN].

## The design

- **Written only when the rate or the date changes.** `clockRead`'s product is 128 bits wide (one `mul`) and good for 584 years, so nothing rebases it and idle cores stay asleep.
- **The kernel clock's latch,** two copies behind a sequence, so a reader never waits for the writer; `clockNow` and the vDSO share the struct and the code.
- **Coarse clocks read the TSC:** slower than Linux's by that read, never stale. Without a tick there is nothing coarse to read. Their resolution is told as 1 ns, which is true.
- **The pages** belong to the kernel and are shared by every space, never freed with one; the data page holds nothing but the clock, as every program can read it.
- **The cost** grows with the programs started: a few page-table entries each.

## The stages

- **1. The clocks by system call:** `clock_gettime`, `clock_getres`, `gettimeofday`, `time`, what the vDSO falls back to; the date from the PC's battery clock.
- **2. The vDSO:** the library built into the kernel, its mappings, `AT_SYSINFO_EHDR`, the clock's functions.
- **3. `getcpu` and `getrandom`** in it; `getcpu` by system call. `TSC_AUX`, which RDPID reads, is the stand-in register of `test-ibrs` and `test-wishes`: those boots keep it and read the core's number by LSL.

**Not in them:** setting the clock (`clock_settime`, `settimeofday`, `adjtimex`), which waits for credentials; the futex functions, with `futex`; UEFI's `GetTime`, for machines without the battery clock.
