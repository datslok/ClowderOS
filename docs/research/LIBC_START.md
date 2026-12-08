# What a libc calls as it starts

Which system calls an ordinary static C program makes before and after its `main`, with musl and with glibc, found by running both on Whisker, and what Linux answers. Written Dec 8, 2026.

Marks: [run] seen on our kernel, [read] read in the source, [inf] inferred.

## The measurement

One `printf` with a string and a floating-point number, linked by lld with prebuilt, unmodified libraries: musl 1.2.6 (Alpine's `musl-dev` 1.2.6-r7) and glibc 2.44 (Debian's `libc6-dev` 2.44-3, with GCC 15.3's `libgcc`). Booted before any of these calls existed; unknown calls answer `-ENOSYS` and are logged.

| Call | musl | glibc | Without it |
|---|---|---|---|
| `set_tid_address` | yes | yes | Both go on [run] |
| `ioctl` (`TIOCGWINSZ`: is it a terminal?) | yes | no, as `fstat` failed | musl buffers fully, not by line [inf] |
| `writev` | yes | no, it uses `write` | musl prints nothing [run] |
| `set_robust_list` | no | yes | goes on [run] |
| `rseq` | no | yes | goes on, without a fast `sched_getcpu` [inf] |
| `getrandom` | no | twice | `malloc`'s key made from two `clock_gettime` calls instead (`__ptmalloc_init`, read in its disassembly) |
| `prlimit64` (`RLIMIT_STACK`) | no | yes | goes on [run] |
| `readlinkat` (`/proc/self/exe`) | no | yes | goes on [run] |
| `fstat` (standard output) | no | yes | goes on, buffered fully [inf] |

So glibc's hello world printed on the kernel as it was; musl's only needed `writev` [run].

## What Linux does (v6.12) [read]

- **`writev`:** a closed fd first; the count cut to 32 bits; none is 0; over 1024 `-EINVAL`; over 8 need `kmalloc`. Segments are read one at a time, a length past a signed size `-EINVAL` (`copy_iovec_from_user`). A lone segment is cut to `MAX_RW_COUNT` before its range is checked, several are checked first (`__import_iovec`). The tty then copies 2048 bytes at a time across segments, so a fault in the first 2048 writes nothing (`iterate_tty_write`).
- **`getrandom`:** unknown flags, or `GRND_RANDOM` with `GRND_INSECURE`, `-EINVAL`. One 32-byte key from the core's generator; up to 32 bytes it is the answer, past that the key of a ChaCha20 stream of the call's own. A fault partway returns the bytes before it (`get_random_bytes_user`).
- **`set_robust_list`:** 24 bytes or `-EINVAL`; the address kept, read only when the thread exits.
- **`set_tid_address`:** the address kept, the caller's thread ID returned; at exit, with other threads left in the space, 0 is written there and a futex woken.
- **`prlimit64`:** limits belong to the process (`signal->rlim`), from `INIT_RLIMITS`: the stack 8 MiB, core dumps 0, most of the rest unlimited. A soft limit over its hard one `-EINVAL`; raising a hard one needs `CAP_SYS_RESOURCE`.
- **`rseq`:** a thread registers 32 bytes or more where the kernel keeps its CPU number, and names a critical section there; preempted, moved or signalled inside it, the thread resumes at the section's abort address. The address must follow the signature the thread registered, else `SIGSEGV`.

Linux has reworked `rseq` since (v7.4-rc5: the update in the exit path, a time slice extension with `rseq_slice_yield`); stage 4 follows that version (`RSEQ.md`).

## The plan

- **Stage 1, the hello worlds:** `writev`, `getrandom`, `set_robust_list`; both programs run by the boot test.
- **Stages 2 and 3, processes and their limits** (`PROCESSES.md`): a `struct Process` apart from the thread, as `fork`, `clone` and open files need it, with `set_tid_address`, `getpid`, `gettid`; then its limits, those on memory and the stack enforced, with `prlimit64`, `getrlimit`, `setrlimit`.
- **Stage 4, `rseq`** (`RSEQ.md`)**:** the cost only when a thread using it is preempted or moved.
- **Left for phase 5:** `fstat`, `ioctl`, `readlinkat`: they ask about open files, the terminal and `/proc`.

## Where the libcs come from

**Only tests may need a download; what the OS itself needs is hosted in the repo** (the user's rule, Dec 8, 2026: not dependent on others' code that might disappear). So the calls are tested by our own program (`tests/programs/startup_check.c`); musl's finished hello world is committed (22 KB, MIT); glibc's (695 KB) is built on each PC by `tools/fetch_glibc.py` (the user's idea) from Debian's packages, as the LGPL asks whoever publishes a linked program to offer the library's source too. How they are linked: `docs/architecture/external.md`.
