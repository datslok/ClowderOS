# Processes, IDs and limits

How a program becomes a process: what its threads share, its ID, its limits. From Linux v6.12's source and our own code as it was on Dec 8, 2026. Stages 2 and 3 of `LIBC_START.md`'s plan; the user's go Dec 8, 2026. Built: `docs/architecture/processes.md`.

Marks: [read] read in Linux's source, [inf] our own reasoning.

## What Linux does [read]

- **IDs (`alloc_pid`):** every thread has one; a process's ID is its first thread's (`getpid` the group's, `gettid` the thread's). Given out in order from 1, up to `pid_max`: 32768, or 1024 a possible CPU if more, at most 4194304. After wrapping, from 300 (`RESERVED_PIDS`). None left: `-EAGAIN`. Kept in an IDR, a 64-way radix tree, changed under a lock and read under RCU.
- **`set_tid_address`** keeps the address and returns the thread's ID. At exit, only if others use the space (`mm_users` over 1), 0 is written there and one futex waiter woken (`mm_release`).
- **Limits** belong to the process (`signal->rlim`), 16 of them, changed under the group leader's `task_lock`, read without it (`rlimit()`, the running thread's process).
- **`do_prlimit`:** the resource past 15 `-EINVAL`, clamped against speculation; soft over hard `-EINVAL`; `RLIMIT_NOFILE`'s hard one over `nr_open` `-EPERM`; raising a hard one without `CAP_SYS_RESOURCE` `-EPERM`. `prlimit64` reads the new limits first (`-EFAULT`), then looks up the ID (`-ESRCH`), then checks the caller may (`-EPERM`).
- **Defaults (`INIT_RLIMITS`):** stack 8 MiB soft; core 0 soft; open files 1024 and 4096; locked memory 8 MiB both; message queues `MQ_BYTES_MAX`; nice and real-time priority 0; processes and pending signals half of `max_threads`; the rest unlimited.
- **`RLIMIT_AS`** against `total_vm`, **`RLIMIT_DATA`** against `data_vm` (private writable, not stack), both in pages, in `may_expand_vm`. A soft `RLIMIT_DATA` of 0 counts as its hard one (for Valgrind); `ignore_rlimit_data` on the command line only warns. `brk` checks `RLIMIT_DATA` in bytes too, the heap plus the program's data (`check_data_rlimit`).
- **`RLIMIT_STACK`** is read at each growth (`acct_stack_growth`), and at exec for `mmap`'s base. Unlimited gives the legacy bottom-up layout only in the generic `mmap_is_legacy`; x86 has its own, which looks at the personality and `vm.legacy_va_layout` alone.

## The design

- **`struct Process`** in `proc/`: a reference a thread, the ID, a lock, the 16 limits; later open files, signals, the parent. `struct Thread` gains its ID and a pointer to its process, which `sched/` never looks into.
  - **Not in the thread:** threads' copies would drift apart.
  - **Not in the space:** two processes may share one (`vfork`, `CLONE_VM`), each with its own limits [inf].
- **The ID tree:** a 64-way radix tree as Linux's IDR, each node marking its full branches, so the next free ID and a lookup both take 3 steps for 32768 IDs (64^3 = 262144). Under a spinlock now; lookups without it once RCU exists, the tree unchanged. The display code's handles can use it later. A plain list grows with the threads; a red-black tree takes about 15 steps and no lock-free readers.
- **An ID is freed at the thread's exit,** until `wait4` makes a dead process keep it for its parent.
- **Limits in `mm/`:** a hook in `struct AddressSpaceMemory` answers the running process's limit, as Linux's `rlimit()`, since `mm/` sits below `proc/`; the tests fake it. It replaces the space's `stackLimit`. The space counts its pages in all and its data pages.
- **Enforced now:** `RLIMIT_AS`, `RLIMIT_DATA`, `RLIMIT_STACK`. The others are stored, each enforced with what it limits (open files, CPU time, locked memory, processes).
- **Every program is root** until credentials exist, so raising a hard limit is allowed.

**Cost:** a struct a process and a tree node a 64 IDs; a pointer chain and two compares when memory is asked for; nothing at a switch.

## Stages

- **Processes and IDs:** the struct, the tree, `getpid`, `gettid`, `getppid` (0 with no parent), `set_tid_address`. musl's hello world then lacks only `ioctl`.
- **Limits:** `prlimit64`, `getrlimit`, `setrlimit`, the three enforced.
