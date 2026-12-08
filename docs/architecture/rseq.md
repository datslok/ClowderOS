# Restartable sequences (rseq)

Covers: `src/syscall/rseq.c`, `src/syscall/rseq.h`, `src/lib/rseq.h`, `tests/rseq_test.c`

A thread's core number kept in its own memory, and a thread that lost its core inside a critical section sent to start over, as Linux v7.4's `rseq(2)`. What it is for and why this design: `docs/research/RSEQ.md`.

## The call

- **Registers** an area (`struct RseqArea`) for the calling thread: 32 bytes aligned to 32, or at least 33 aligned to 64, as `AT_RSEQ_FEATURE_SIZE` and `AT_RSEQ_ALIGN` tell programs. Other sizes `-EINVAL`, memory out of reach `-EFAULT`. The area's fields are reset, an old section cleared.
- **A second time:** `-EBUSY`; with another address or size `-EINVAL`, another signature `-EPERM`.
- **Unregisters** what was registered, with the same checks; the area then says core 0 and -1 (none). An area out of reach is `SIGSEGV`.
- **The slice extension** may be asked for, and the area's flags say it is not there.

## Keeping it true

- **The switch marks** a registered thread leaving its core (`switchedOut`), no more: a page fault cannot be taken there.
- **The way back to user mode** (`resumeRseq` in `syscallExitToUser`), once nothing else is left to do, clears the mark and calls `rseqResume` with interrupts off. If user memory was not there, it calls it again with interrupts on, where the page can be brought in, then looks at all the work again. A second failure is `SIGSEGV`.
- **The core's number:** a 32-byte area gets it after every switch. A larger one only when the core changed, and a program that wrote the kernel's fields meanwhile is ended.
- **The section** (`struct RseqSection`) is looked at only when an interrupt came in from user mode. Inside it, the thread goes to its abort address; either way the section is cleared. The abort address must lie in user space and follow the thread's signature, else `SIGSEGV`.
- **The node and the concurrency ID are 0:** no NUMA, and one thread a space until `clone`.

**Cost:** a load and a compare a switch, one more a return to user mode; nothing else for a thread without an area, or not switched out.

## Tests

- **Unit tests:** the refusals; a section's first and last byte and one outside each; forged sections; both behaviours; a failed try made again; the switch's mark.
- **`rseq_check` in `boot-elf-test`,** beside a kernel thread wanting its core: it spins inside a section until preempted, with each size of area; its page dropped, the core's number comes back through a page fault; its area unmapped, `SIGSEGV`.
