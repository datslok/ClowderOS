# Restartable sequences (rseq)

What `rseq(2)` is for, what Linux's newest version does, and our design. Stage 4 of `LIBC_START.md`'s plan; the user's go Dec 8, 2026. Built: `docs/architecture/rseq.md`.

Read: Linux v7.4-rc5's `kernel/rseq.c`, `include/linux/rseq_entry.h`, `include/linux/rseq.h`, `include/linux/rseq_types.h`, `include/uapi/linux/rseq.h`, `fs/binfmt_elf.c`, `init/Kconfig`; v6.12's `kernel/rseq.c` beside it. Marks: [read] read there, [inf] our own reasoning.

## What it is for

Data kept per core needs no atomic instruction, if the thread is not moved or preempted between reading its core's number and the last store. `rseq` lets a thread notice: it names its critical section in memory shared with the kernel, and if it loses the core inside, it resumes at an abort address and starts over. The same memory holds the core's number, so reading it is a plain load. Users: glibc's `sched_getcpu`, TCMalloc's per-core caches.

## What Linux does [read]

- **The area:** `cpu_id_start`, `cpu_id`, `rseq_cs` (the section's address), `flags`, `node_id`, `mm_cid`, `slice_ctrl`, then a byte that makes `AT_RSEQ_FEATURE_SIZE` 33, so it can be told from the original 32. `AT_RSEQ_ALIGN` is 64.
- **Two behaviours by size:** 32 bytes is the original (v1), the IDs written after every switch, as TCMalloc relies on. Larger is v2: written only when an ID changed, and the program killed if it wrote the kernel's fields. v2 also may use the slice extension.
- **The switch only marks the thread;** the work is done on the way to user mode, first with interrupts off and page faults disabled, then, if that failed, in task context. A failure there is `SIGSEGV`.
- **A section is looked at only after an interrupt from user mode** (`user_irq`), as it may make no system call. Outside its range it is only cleared. `rseq_debug=` turns on fuller checks; off by default.
- **Two checks always made on the abort address:** in user space, as `iret` would return to a kernel address; the 4 bytes before it the registered signature, so an attacker able to write a section cannot jump where they like.
- **Registering again** is `-EBUSY`, with another address or size `-EINVAL`, another signature `-EPERM`. Unregistering resets the IDs.
- **The slice extension:** a thread holding a lock sets `request`; at the end of its slice it gets 5 us more (up to 50), then must call `rseq_slice_yield`. Off in the default configuration. It needs a timer, work at a call's entry, and a `prctl`.
- **`CONFIG_RSEQ` selects `membarrier`,** whose rseq command makes other cores restart their sections.

v6.12 did the update in task context on every return after a switch, whatever the size.

## The design [inf]

- **The newest version:** v2 spares the write for a thread that slept in a call and woke on the same core.
- **One function tried twice,** interrupts off and then on, where Linux has a fast and a slow path.
- **No event flags:** the frame's vector slot says whether an interrupt or a call came in, and comparing the core with the one last written says whether it changed. A thread moved away and back reads as unmoved; its number is right, so only Linux's check of the kernel's fields is skipped there.
- **Plain copies** (`copyFromUser`): one read and two writes when the core changed. Linux uses single loads and stores under one lifting of SMAP; measure before trading for it.

**Cost:** one load and compare a switch, one a return to user mode. The rest only for a registered thread after a switch: one copy in; two out for a new core; three more when it was in a section.

## Later (`ROADMAP.md`)

- **With `clone` and `fork`:** reset for a thread sharing its space, inherited by `fork`; `mm_cid`, 0 until then; `membarrier`.
- **The slice extension:** only useful once threads share locks.
- **With signals and `execve`:** a signal inside a section aborts it before the handler runs (a v1 area's IDs written again too); a new program starts unregistered.
