# Per-core data

Covers: `src/arch/per_core.c`, `src/arch/per_core.h`, `tests/fake/arch/per_core.h`

Data each core keeps for itself, as Linux's per-CPU section: each core has a copy, found through its GS base in one instruction, in interrupt and NMI handlers too. The research, FreeBSD's struct it was weighed against and the sources: `docs/research/SMP.md`.

## The section and its copies

- **Declared where it is used:** a system marks its variable `PER_CORE`, `static` in its own `.c` file, as `RO_AFTER_INIT` (`arch/sections.h`). No central struct, so `arch/` never names the NMI's or the timer's types, and no system sees another's state.
- **The template:** the linker gathers every `PER_CORE` variable into `.data..percore`, placed in the read-only segment between `.rodata` and `.data` (whose `.data.*` would take it otherwise; the program headers' permissions are stated, not taken from the sections). It holds the starting values and is never written: a plain access, a forgotten `THIS_CORE`, faults, which `boot-write-per-core-test` checks. Linux's boot CPU writes into its section early, so its other cores' copies start from those writes; ours start clean.
- **A core's copy:** the GS base is the copy's distance from the template (Linux's `this_cpu_off`, x86-64 since 6.15 [unverified release]), so `%gs:` plus a variable's own address lands in the copy.
- **The boot core's** copy is room in `.bss` the template's size, aligned as it: `perCoreMakeBoot`, the first thing in `kernelMain`, makes it (`perCoreMake`: the template copied, its offset and number filled). The GDT in it is loaded, and only then is it used, as loading GS's null selector clears its base on Intel (`perCoreUse`: `GS_BASE` written, `KERNEL_GS_BASE` zeroed, as FreeBSD, for `swapgs` once user mode exists). Another core's copy is whole pages from `kmalloc`, made by the boot core before the wake, which reaches into it with `perCoreIn` (Linux's `per_cpu_ptr`, by offset); the core uses it once its GDT is loaded (`docs/architecture/smp.md`); the linker script asserts the template's alignment is at most a page.
- **Size:** 31 KiB a core today, the NMI's two log rings (8.4 KiB), the machine-check banks (7.3 KiB) and the page of the GDT and TSS among it; the boot logs it. The linker puts the most aligned first, so that page leaves no hole before it.

## Reaching it

| Form | Is | Linux's |
|---|---|---|
| `THIS_CORE(name)` | The running core's copy as an lvalue: one `%gs:`-relative instruction, `++` included, so an interrupt on the same core cannot tear it | `this_cpu_read`, `this_cpu_write`, `this_cpu_inc` |
| `THIS_CORE_POINTER(name)` | A pointer to it: one `add %gs:perCoreOffset`, in assembly so the compiler cannot take it for the template's address | `this_cpu_ptr` |
| `thisCoreNumber()` | The running core's number, 0 for the boot core | `smp_processor_id` |

- **A pointer stays valid** while the code cannot move to another core: with interrupts off, in a handler, or (as now) while threads stay on their core. Once threads move between cores, taking one needs preemption off.
- **Where one instruction must be promised,** not left to the compiler, the operation is assembly with `%%gs:` written out, as Clang drops the segment from a `__seg_gs` operand in inline assembly: the preemption count's five operations (`arch/preempt_count.h`, `docs/architecture/sched.md`), whose word `preemptCount` starts every core's copy as `PREEMPT_ENABLED`.
- **The pure code takes a pointer,** as before (`nmiHandle`, `mcePoll`, the buddy and slab with a core index): only the glue around it reads GS, so the Windows tests are unchanged.
- **In the Windows tests** Windows keeps its own thread data in GS, so `tests/fake/arch/per_core.h` makes `PER_CORE` nothing and `THIS_CORE` the variable itself: one core, number 0. `arch/per_core.c` is left out of the test build.

## What is per-core

| System | Its state |
|---|---|
| `irq/nmi.c` | The NMI's state, rate limits and its deferred log's rings |
| `irq/work.c` | The irq work list, and whether the core's APIC takes its interrupt yet |
| `irq/apic.c` | The APIC's ops and registers, its LVT count |
| `time/kernel_timer.c` | The timer queue on the core's own APIC timer |
| `mce/kernel_mce.c` | The banks, their poll and the work printing what an #MC logged |
| `random/kernel_random.c` | The ChaCha20 generator |
| `arch/spinlock.c`, `init/memory.c` | The core's number, for the queue's nodes, the page caches and the slab's magazines |

Not per-core data: the queue nodes, page caches and magazines, arrays one per core counted, as other cores reach them (`docs/architecture/smp.md`). Still one copy, for later stages of the roadmap's step: the vector map (`irq/lines.c`; lines choose a core by free vectors). Per core now too: each started core's GDT and TSS (`smp/wake.c`, as Linux's `gdt_page` and `cpu_tss_rw`; the boot core's stay static, loaded before any GS) and the guard-page watch list (`irq/exceptions.c`).

## Tests

- `boot-test` expects `per-core: <size> B a core; the boot core's copy reached through GS, checked`: `perCoreCheck` writes a word through `THIS_CORE`, then reads the template unchanged, the copy changed, and `THIS_CORE_POINTER` at the copy's address. Seen failing: GS never written (the write faulted on the template).
- `boot-write-per-core-test` writes a per-core variable without `THIS_CORE` and wants the page fault. Seen failing: the template moved into `.data`.
- Every converted system runs in the other boot tests on the boot core's copy; a missed one would write the read-only template and fault.
