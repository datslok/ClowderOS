# Locks

Covers: `src/arch/spinlock.c`, `src/arch/spinlock.h`, `src/arch/seqcount.h`, `src/arch/interrupt_flag.h`, `tests/seqcount_test.c`, `tests/thread_helpers.c`, `tests/thread_helpers.h`, `tests/fake/arch/interrupt_flag.h`, `tests/fake_interrupt_flag.c`

The kernel's spinlock, Linux's qspinlock, and what each shared structure holds while cores run at once. The research, the ticket lock it was weighed against and the sources: `docs/research/SMP.md`. Tests: `tests/spinlock_test.c`, and a `*_cores_test.c` beside each structure's tests.

## The lock

A `struct SpinLock` is one 32-bit word, Linux's layout for fewer than 16K cores: a locked byte, a pending byte, and a tail naming the last queued waiter (its core plus one, 14 bits, and its node, 2 bits).

- **Uncontended:** `spinLock` is one compare-exchange, 0 to locked, inline; `spinUnlock` a plain byte store, which x86 orders after everything done under the lock, so no locked instruction. `spinTryLock` looks first and gives up at once.
- **The second waiter** sets pending and spins on the word; when the owner leaves it takes the lock and clears pending in one 16-bit store. A waiter finding a hand-over from owner to pending in progress waits for it a bounded time (Linux's 512 tries on x86) before queuing.
- **The third and later** queue (Mellor-Crummey and Scott's MCS): each swaps its node into the tail and spins on its own node's line until its predecessor hands over, so a release disturbs one waiter, not all. The head waits for owner and pending to leave, then takes the lock, clearing the tail in one compare-exchange if it is last, else handing the head on.
- **A waiter that set pending and found a queue** clears it again and queues, as Linux's.
- **Nodes:** four a core (`struct SpinNodes`, one 64-byte line), one for each context that can interrupt the one before: a task, a soft interrupt, an interrupt, an NMI. The first node's count says how many are in use. Deeper nesting has no node and spins on the trylock, as Linux's.
- **Where the nodes are:** `spinLockUseCores` names every core's nodes and reads the running core's number (one `%gs:` read); until memory starts, one core, number 0, with nodes of its own, then an array for every core counted (`docs/architecture/smp.md`). Only the slow path asks.
- **Interrupts:** `spinLockIrqSave` turns them off first and returns the flags for `spinUnlockIrqRestore`, for a lock an interrupt handler also takes, which would otherwise wait forever on its own core's lock. NMI and #MC handlers take no ordinary lock (their per-core rings), but port 0x61's (`nmi.md`).
- **Preemption:** a held lock holds it off (`arch/preempt.h`, `docs/architecture/sched.md`), as Linux's: `spinLock` and a successful `spinTryLock` raise the count first, a failed try lowers it again, and `spinUnlock` lowers it after the release, switching there if a switch was wanted meanwhile. The slow path tries by `spinTryAcquire`, the word alone (Linux's `queued_spin_trylock`), as `spinLock` already raised the count: a second raise there left a core unable to switch for good. `spinUnlockIrqRestore` restores interrupts before lowering it, Linux's order, so the switch can happen at once.
- **Fair:** first come, first served (tested with seven waiters).
- **Cost** grows with contention on a lock, not with how many locks exist: 4 bytes a lock, a line a core.

## Sequence counts

`arch/seqcount.h`, Linux's `seqcount_t`: data one writer changes under a lock it holds, read by other cores without it. The count is odd while a write is under way; a reader copies the data, then tries again if the count was odd or has moved.

- **Why not a lock for readers:** a reader writes nothing, so it bounces no cache line back to the writer, and many cores may read at once.
- **The data** is read and written with relaxed atomics, one field at a time; the fences are Boehm's for seqlocks in C11's model, compiler barriers only on x86.
- **Never on the writer's own core:** a reader interrupting its writer would spin forever. Where that can happen (a machine check reading the clock), Linux's two-copy latch is used instead (`time/clock.h`).
- **Tests:** a read across a write retries, one without does not, and a reader racing a writer on another thread over 2 million writes never keeps a torn pair.

## The interrupt flag

`arch/interrupt_flag.h` holds `cli`, `sti`, the save and restore, and whether interrupts are on (`cpuInterruptsEnabled`, Linux's `!irqs_disabled()`, which the call across cores checks), apart from `arch/cpu.h` (the idle wait lives in `arch/idle.h`, its own section, `docs/architecture/stop.md`), so the Windows tests, which cannot run `cli`, put `tests/fake/arch/interrupt_flag.h` in its place: a flag a thread, which tests read to check a lock turned interrupts off.

## What each structure holds

| Structure | Held | Doc |
|---|---|---|
| The log's ring | `bufferLock`, interrupts off, one record at a time; one core prints, the others leave their lines | `log.md` |
| An IOAPIC's window | the chip's lock, interrupts off, a pin change at a time; none for the EOI register | `apic.md` |
| Vector maps | one lock, Linux's `vector_lock`; the handler table none (one pointer an entry) | `apic.md` |
| Port 0x61 in the NMI | Linux's `nmi_reason_lock`, by trylock in a loop | `nmi.md` |
| The buddy | the shared lists' lock, and a lock a core's cache, taken first; a free claimed by compare-exchange | `memory.md` |
| The slab | a lock a class (lists, free lists, store); magazines none, interrupts off; a slot's bit atomic | `slab.md` |
| The vmalloc area | one lock for both trees; a free claims its range first | `vmalloc.md` |
| The kernel's page tables | none: ranges differ; a missing table hooked in by compare-exchange | `paging.md` |
| A run queue's load averages | the queue's lock to write; readers on other cores by a sequence count; threads woken elsewhere put their share in atomic sums | `sched-pelt.md` |

Lock order, where two are held: a buddy cache's before the buddy's; a slab class's before the buddy's; the vmalloc area's before a slab class's (its records). No class's lock is held while another's is taken.

## Tests on threads

The unit tests run the kernel's code on real Windows threads, each standing in for a core (`tests/thread_helpers.h`): a core number a thread, nodes for eight cores, and a fixed random sequence a thread, so a run differs only by the threads' timing.

- **Never hanging:** a wait (`TEST_WAIT_FOR`) and a join give up after 5 s, a time far past any wait that will end, so a broken lock fails its test instead of hanging the run; what threads share is static, so a thread a failed test leaves stuck writes into no finished test's stack.
- **Seen failing:** each lock's tests caught it planted out, most every time; a race whose window is a few instructions, such as the log's look after letting go, no test can open on demand.
