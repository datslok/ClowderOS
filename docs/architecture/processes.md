# Processes and their IDs

Covers: `src/proc/process.c`, `src/proc/process.h`, `src/proc/kernel_process.c`, `src/sched/thread_id.c`, `src/sched/thread_id.h`, `src/lib/id_tree.c`, `src/lib/id_tree.h`, `src/syscall/process.c`, `tests/process_test.c`, `tests/id_tree_test.c`

What a program's threads share, and the numbers programs know each other by, as Linux v6.12's. What Linux does and why this design: `docs/research/PROCESSES.md`.

## A process

**`struct Process`** holds a reference a thread and its ID, its first thread's (Linux's `tgid`). Its limits come next, later its open files, signals and parent (`ROADMAP.md`). A thread points to its process, and `src/sched/` never looks into it; a kernel thread has none.

- **Begun** with its first thread (`userThreadCreateOn`, then `processStart`).
- **`processExit(exitCode)`,** Linux's `do_exit`, is how a user thread ends, by `exit`, `exit_group` or a fatal signal: its process let go, freed by the last thread, then `threadExit`. This happens while the thread can still sleep, as closing files will need.
- **A misused reference count** is logged once and the process leaked, as a thread's (`sched-cores.md`).

## Threads' IDs

Every thread has one, kernel threads too; a core's idle thread is 0. Fault lines show it after the name, `hello[7]: segfault at`.

- **In order,** from 1 up to Linux's default `pid_max`: 32768, or 1024 a possible core if more, at most 4194304. So a freed ID is not used again until the numbers wrap, to 300 (`RESERVED_PIDS`). None left is `-EAGAIN`.
- **Taken before the thread is made,** found (`threadFind`) only from `threadWakeNew` on, so nobody finds a half-made thread. A find holds the thread for its caller.
- **Released as the thread begins its exit** (the run queue's `exiting` hook), before it lets go of itself: a thread found can always be held. Once `wait4` exists, a dead process keeps its ID for its parent.

## The ID tree

A 64-way radix tree from a number to a pointer, Linux's IDR, usable later for the display code's handles.

- **A node** has 64 slots and a word marking its full ones: a taken ID in the lowest level, a branch with no free ID above. The next free ID is found by a bit scan a level.
- **Pure:** the caller's lock guards it, and its nodes come and go in lists. A take lacking a node changes nothing and says so; the caller allocates one without the lock, where memory can be reclaimed, and tries again. Linux fills a per-core store first (`idr_preload`).
- **Ready for lookups without the lock** once RCU delays the frees: links are published whole, a node knows its own level, and a freed node's slots stay as they were.

**Cost:** 3 steps for a lookup or a take among 262144 IDs, at most 9 for a take whose branch is full from its start on. A node is 536 bytes, in kmalloc's 1 KiB class, one for 64 IDs. Nothing at a switch.

## The calls

- **`getpid`** answers the process's ID, **`gettid`** the thread's.
- **`getppid`** is 0: the kernel started every program so far, as Linux's `init`.
- **`set_tid_address`** keeps the address unread and answers the thread's ID. Writing 0 there at the exit, for a thread sharing its space, comes with `clone` and `futex` (`ROADMAP.md`).

## Tests

- **The tree** against a plain array over 60000 random takes and releases; the one free ID in a full tree of 262144; every node counted.
- **IDs:** the wrap, no memory, four cores taking and releasing at once. **Processes:** two threads sharing one, freed by the last.
- **`boot-elf-test`:** `startup_check` asks for its IDs; every program's ID is higher than the last one's, finds nothing before it runs and nothing after its exit.
