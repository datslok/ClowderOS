# The NMI

Covers: `src/irq/nmi.c`, `src/irq/nmi.h`, `src/irq/work.c`, `src/irq/work.h`, `src/lib/ratelimit.c`, `src/lib/ratelimit.h`

The NMI, the interrupt nothing can mask, handled rather than a panic: Linux's nested-NMI entry, its `exc_nmi` and `default_do_nmi`, its messages and settings. The research, sources and numbers: `docs/research/NMI_MCE.md`. Tests: `tests/nmi_test.c`, `tests/irq_work_test.c`, `tests/ratelimit_test.c`, `tests/deferred_log_test.c`, `boot-nmi-test`, `boot-nmi-panic-test`, `boot-nested-nmi-test`.

## The entry

After an NMI the CPU holds back the next one until an IRET, but any IRET: a fault's inside the handler, or one on purpose. The next NMI then comes in at once and the CPU writes its frame at the same top of the same IST stack, over the running one's. `nmiEntry` (`src/arch/interrupt_stubs.S`) is Linux's answer, in our own code:

| From the stack's top T | Holds |
|---|---|
| T-40..T | The CPU's frame |
| T-48 | RDX, saved first |
| T-56 | The flag: an NMI is running |
| T-96..T-56 | The iret frame, which the exit returns through |
| T-136..T-96 | The outermost frame, copied once and never changed: the interrupted code's, as C sees it |
| below | The error code and vector words and the registers: the rest of `struct InterruptFrame` |

- **Nested** when the interrupted RIP lies in `nmiRepeat..nmiRepeatEnd` (just return: the running one is about to go round), or the flag is set, or the interrupted RSP is on this stack with the direction flag set (the exit sets it just before clearing the flag, and nothing else on this stack does).
- **A nested NMI runs nothing:** it points the iret frame at `nmiRepeat` and returns. The running one's exit then goes round once more instead of returning, as the CPU keeps one NMI too.
- **The C side, `nmiDispatch`,** runs counted as an NMI and a hard interrupt in the preemption count (Linux's `__nmi_enter`, `docs/architecture/sched.md`), so nothing in it switches threads. It is never entered nested on the kernel path; its own latch (`nmiEnter`, `nmiLeave`, Linux's `nmi_state`) guards the user-mode path, which this table never reaches.
- **GS on the kernel path** is saved, set to the core's and put back around `nmiDispatch`, as for `interruptCommon`'s IST vectors and for the same reason (`interrupts.md`).
- **From user mode** (`nmiFromUser`, Linux's user path): `swapgs`, the CPU's frame copied to the thread's stack top and the frame built there, `nmiDispatch`, out by the `syscall` entry's `iret`, which ends the NMI's blocking; no work before user mode, as Linux's (`syscalls.md`).
- **CR2 is kept** across it, as the NMI may have come before a page fault's handler read it.
- **The flag starts clear** as the IST stacks are zeroed; the gate moves to `nmiEntry` only once its stack exists (`docs/architecture/interrupts.md`). FRED's CPUs will need none of this: the roadmap's FRED step.

## What an NMI does

`nmiHandle`, Linux's `default_do_nmi`, pure and tested on Windows:

- **Every `NMI_LOCAL` handler runs,** as two sources may share one latched NMI; one claiming it ends it. If more than one claimed it, the next NMI at the same RIP that nobody claims is the second source's, already handled: swallowed and counted, as Linux's back-to-back check.
- **Then port 0x61's reason:** bit 7, a PCI system error: `NMI: PCI system error (SERR) for reason %02x on CPU %d.`, `Dazed and confused, but trying to continue`, the line cleared and turned off (bit 2 written). Bit 6, an I/O channel check: `NMI: IOCK error (debug interrupt?) for reason %02x on CPU %d.`, the registers (`exceptionShowRegisters`), the line cleared (bit 3) and turned back on 2 s later, Linux's 20000 waits of 100 µs. `NMI_SERR` and `NMI_IO_CHECK` handlers may claim them first. The port is the platform's, so one core at a time reads and handles it, under Linux's `nmi_reason_lock`, taken by trylock in a loop as Linux's (`tests/nmi_cores_test.c`).
- **Else unknown:** `NMI_UNKNOWN` handlers, then `Uhhuh. NMI received for unknown reason %02x on CPU %d.` and `Dazed and confused, but trying to continue`, each rate-limited, and the kernel goes on, Linux's default: some machines send NMIs "for bizarre random reasons".
- **Settings,** Linux's, all off: `unknown_nmi_panic` (or `sysctl.kernel.unknown_nmi_panic=`) and `sysctl.kernel.panic_on_unrecovered_nmi=` panic on an unknown NMI or SERR, `sysctl.kernel.panic_on_io_nmi=` on IOCHK, each `NMI: Not continuing` (`NMI IOCK error: Not continuing`), the call stack from the interrupted code.
- **Handlers** (`nmiRegister`, Linux's `register_nmi_handler`): run in the order added, or first (`NMI_FLAG_FIRST`); return `NMI_DONE`, `NMI_HANDLED` or how many sources they handled. Published by a release store, so an NMI reads the list without a lock; none is removed yet. Each is timed: one running 1 ms or more (`NMI_LONGEST_NS`, Linux's `nmi_longest_ns`) is logged when it is its longest yet, `INFO: NMI handler (<name>) took too long to run: 2.500 msecs`. None is registered yet but the boot test's; the SMP step adds stopping cores and backtraces.
- **Rate limits** (`src/lib/ratelimit.h`, Linux's `___ratelimit`; written by `logWriteLimitedTo`, `src/log/log.h`): ten lines in 5 s, then the first line after says `<function>: N callbacks suppressed`. A core's own, where Linux's are global behind a trylock: an NMI takes no lock.

## Its lines

An NMI may have interrupted a write to the log, so its lines go to the core's deferred log (`docs/architecture/log.md`), each message one marked batch, the IOCHK's lines and registers one batch together. Once it has returned, irq work copies them into the kernel's log with their own times. Another core's handler (the NMI backtrace's, `docs/architecture/stop.md`) writes the same log (`nmiThisCoreLog`). The IOCHK's registers come with their call trace now, as Linux's `show_regs`.

- **Irq work** (`src/irq/work.h`, Linux's `irq_work`): a lock-free list a core, pushed by compare-exchange, so an NMI coming in the middle of a push pushes safely around it. The push onto an empty list raises `VECTOR_IRQ_WORK` (0xf6) by a self-IPI (`apicSelfIpi`); a work already waiting is not pushed twice; the interrupt takes the whole list, clears each work's flag and runs it, so a work may queue itself again. Before the APIC runs, work waits and `irqWorkStart` raises it.
- **From an NMI, the xAPIC's ICR:** `apicSelfIpi` and `apicSendNmi` leave a sender they interrupted able to go on, and a shorthand leaves its destination alone (`docs/architecture/apic.md`).

## Per core

Each core's `struct NmiCore` (its latch, back-to-back state, counts, rate limits, deferred log of 16 KiB, two 8 KiB rings, Linux's old per-core NMI buffer, as a backtrace with its call trace is about 4 KiB) and irq work list are its per-core data (`docs/architecture/per-core.md`).

## Cost

Nothing until an NMI comes; then the handlers, a port read, and a self-IPI if it wrote lines.
