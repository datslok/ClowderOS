# All cores started

How the kernel brings up every core, not only the boot core: waking them, the data each core keeps for itself, the locks between them, interrupt vectors a core, and sizes that depend on how many cores there are. From the Limine protocol and loader, Linux, FreeBSD, Managarm and the Intel SDM. Written Dec 2, 2026, before the code. What runs today on one core: `docs/architecture/` (apic, nmi, mce, time, memory, slab).

Tags: **[read]** is stated in a source, **[inf]** is our inference, **[unverified]** was recalled or second-hand.

## Sources

- Limine protocol (`limine-protocol` 877c2d4c50e1, `PROTOCOL.md`, the MP feature and the entry state); the Limine loader (trunk 7166c8600f2a, `common/sys/smp.c`).
- Linux (torvalds/linux 693c2e04e3f1, v7.4-rc5): `arch/x86/kernel/smpboot.c`, `head_64.S`, `setup_percpu.c`, `tsc_sync.c`, `apic/vector.c`, `apic/x2apic_phys.c`; `arch/x86/realmode/rm/trampoline_64.S`; `arch/x86/include/asm/percpu.h`, `irq_vectors.h`; `kernel/cpu.c`, `kernel/smp.c`, `kernel/irq/matrix.c`, `kernel/locking/qspinlock.c`; `mm/slub.c`, `mm/page_alloc.c`. Documentation: `timers/no_hz.rst`, `locking/lockdep-design.rst`, `arch/x86/x86_64/fsgs.rst`.
- Linux master, read Dec 3, 2026 for stages 6-9: `arch/x86/kernel/cpu/topology.c`, `topology.h`, `topology_common.c`, `topology_ext.c`, `topology_amd.c`; `arch/x86/kernel/tsc_sync.c`; `mm/page_alloc.c` (`zone_batchsize`, `zone_highsize`, `zone_set_pageset_high_and_batch`, `nr_free_zone_pages`). QEMU master: `target/i386/tcg/system/misc_helper.c`, `target/i386/tcg/misc_helper.c`, `target/i386/cpu.c`.
- FreeBSD (main d419e4933f7c): `sys/amd64/amd64/mp_machdep.c`, `sys/x86/x86/mp_x86.c`, `sys/amd64/include/pcpu.h`.
- Managarm (2a807f4d09a7): `kernel/thor/arch/x86/cpu.cpp`, `trampoline.S`, `thor-internal/arch/cpu-data.hpp`.
- Intel SDM vol. 3, chapter 13 (the x2APIC's ICR) [unverified: not re-read for this step].

## Waking the cores

### The classic way: INIT, SIPI, SIPI [read]

A sleeping core wakes on an INIT message, then a STARTUP message (SIPI) naming a 4 KiB page below 1 MiB where it starts in 16-bit real mode. A small trampoline there climbs to 64-bit mode and jumps into the kernel.

| | After INIT | Between SIPIs | Waits for the core |
|---|---|---|---|
| Linux | 0 on Intel from the Pentium Pro, AMD from family 0xf (`init_udelay`); 10 ms on older | 10 µs (300/200 µs on older) | 10 s (`cpuhp_wait_for_sync_state`) |
| FreeBSD | 10 ms | 200 µs, twice | about 5 s, then panics `AP #%d (PHY# %d) failed!` |
| Managarm | 10 ms | 200 µs, twice | for ever (spins on `pause`) |
| Limine | 10 ms | 200 µs (SDM 8.4.4.1) | about 1 s a core (100 × 10 ms) |

- **Linux starts cores in parallel** (`cpuhp.parallel`, on by default): every core runs the trampoline at once, finds its own number by searching `cpuid_to_apicid[]` for its APIC ID, and takes a lock only for the one shared real-mode stack. Primary threads first, then their siblings (microcode updates).
- **Managarm** sends the second SIPI before letting the core past its first stage, so a core that woke on the first SIPI does not run the boot code twice.

### Limine's way [read]

- **The MP request** (`limine_mp_request`, flag bit 0: x2APIC if possible) makes Limine start every core itself, INIT-SIPI-SIPI as in the table, and park each one spinning on `goto_address` in its `limine_mp_info`. Without the request no core is started.
- **The response:** `bsp_lapic_id`, `cpu_count` (the boot core included) and `cpus[]`: each core's ACPI processor UID, APIC ID, `goto_address` and `extra_argument` (the kernel's). All of it is in the loader's reclaimable memory.
- **Release:** the kernel fills `extra_argument`, then stores `goto_address` with release ordering; the core reads it with acquire and jumps, RDI pointing at its `limine_mp_info`. Its stack is the loader's (64 KiB by default), its page tables the boot core's at the hand-over, its GDT the loader's, no IDT and no TSS (base revision 5 and later; we ask for 6).
- **Its APIC** (base revision 5+): enabled, spurious vector 0xff, TPR 0, every LVT masked; the MADT's NMI pins set but masked. MTRRs copied from the boot core.
- **What it skips:** MADT entries not enabled (it ignores ACPI 6.3's Online Capable bit, so hot-pluggable cores are never started), APIC ID 0xff, x2APIC IDs past 0xfe without x2APIC, duplicates. **A core that fails to start is left out of `cpus[]`** after `smp: FAILED to bring-up AP`: `cpu_count` can be lower than the MADT's.
- **[inf] The parked core lives in the loader's memory:** its code, stack, GDT and page tables. The kernel must release every core onto its own tables and stack before giving that memory to the buddy.

## Data a core keeps for itself

Every per-core thing today (the NMI's state, the irq work list, the machine-check banks, the timer queue, the random generator, the page caches and slab magazines, the vector map, the APIC) is one static copy "until the SMP step". Each core needs a way to find its own copy fast, in interrupt handlers too.

### Two designs, the same cost at run time [read]

- **A struct and a self pointer** (FreeBSD's `struct pcpu`, Managarm's `AssemblyCpuData`): the GS base points at the core's struct, whose first word points at itself. A field is one `mov %gs:offset`; a C pointer is one `mov %gs:0`. Every per-core variable is a field of the one struct.
- **Linux's per-CPU section:** `DEFINE_PER_CPU` anywhere puts a variable in `.data..percpu`; each core gets a copy of the whole section, and the GS base holds that core's offset. A read is the same one `%gs:` instruction; a pointer is a load of `this_cpu_off` and an add. Subsystems add variables without touching a central struct.
- **[inf] For us, Linux's way:** a central struct would live in `arch/` (layer 1) yet hold the NMI's, the timer's and the machine checks' types from layers 6 to 8, which our layering forbids, and it would make every system's per-core state visible to all. With a section, each system declares its own per-core variable, `static` in its own `.c` file. The cost is a linker-script section and one allocation of the copies at boot.
- **Preemption [read]:** a one-instruction `%gs:` read-modify-write cannot be torn on its own core; a pointer taken and then used needs interrupts off (later, preemption off) so the code is not moved to another core in between.
- **User mode later [read]:** on entry from user mode `swapgs` swaps GS base (MSR 0xc0000101) with `IA32_KERNEL_GS_BASE` (0xc0000102); NMI, #MC and #DB can arrive with either one live, which Linux's `paranoid_entry` sorts out. Set `KERNEL_GS_BASE` to 0 at boot, as FreeBSD does. FSGSBASE (`rdgsbase`, `wrgsbase`; CPUID 7 EBX bit 0, CR4 bit 16) is cheaper than the MSR but is for context switches; one MSR write a core at boot is nothing.
- **Clang [unverified]:** `__seg_gs` (address space 256) lets C read `%gs:` directly; Linux does this with `CONFIG_USE_X86_SEG_SUPPORT`. Inline assembly does the same.

### Linux's setup [read]

- `setup_per_cpu_areas` copies the section for every possible core (2 MiB atoms, embedded in the direct map), and fills each copy's `this_cpu_off`, `cpu_number`, APIC ID and ACPI ID. The boot core runs on the section's own copy until then, and `switch_gdt_and_percpu_base(0)` moves it to its new one.
- `setup_percpu.c` prints `NR_CPUS:%d nr_cpumask_bits:%d nr_cpu_ids:%u nr_node_ids:%u`.
- The hottest fields (`current_task`, `cpu_number`, the stack's top) sit together in one cache line (`DECLARE_PER_CPU_CACHE_HOT`, Linux 6.15 era [unverified release]).

## Locks

Nothing takes a lock today. Once cores run together, every shared structure needs one: the log ring and consoles, the serial port, the buddy's free lists, the slab's shared stores, the vmalloc area's tree, the kernel's page tables, the IOAPIC's select-then-access window (Linux's `ioapic_lock`), the vector maps, the interrupt handler table, port 0x61 in the NMI (Linux takes a trylock there).

### Ticket lock or queued lock [read]

| | Ticket lock | Linux's qspinlock (MCS) |
|---|---|---|
| Size | 4 bytes | 4 bytes: locked byte, pending bit, tail |
| Uncontended | one atomic add | one compare-exchange |
| Fair | yes, first come first served | yes |
| Under contention | every waiter spins on the lock's own line: each unlock invalidates every waiter's copy, so its cost grows with the waiters | a second waiter spins on the word (pending); a third and later queue, each on its **own** cache line, so an unlock touches one other core |
| Needs | nothing | four MCS nodes a core (task, soft interrupt, interrupt, NMI), one 64-byte line |

- Linux used ticket locks from 2.6.25 (2008) and qspinlock from 4.2 (2015) [unverified dates]. qspinlock's base is Mellor-Crummey and Scott (1991).
- **[inf] For us, qspinlock:** the same size and the same cost uncontended, and its cost under contention stays flat as cores grow (16 threads on the dev PC); rule 13 rules out the ticket lock as only easier.
- **Interrupts [read]:** a lock an interrupt handler also takes is taken with interrupts off (`spin_lock_irqsave`, the flags restored at unlock), or the handler deadlocks on its own core. NMI and #MC handlers take no ordinary lock: they use their own core's deferred log and record ring, as ours already do.
- **Lock order [read]:** Linux's lockdep records every A-then-B order it sees and reports a cycle the first time it is possible, no deadlock needed. A cheap form: a rank a lock class and a per-core stack of held ranks, checked in debug builds. Later, not this step.

## Topology [read]

Which cores share a package (a chip in a socket), a die, a core (threads), from the APIC ID's bits: each level owns a field of the ID, its width a "shift".

- **Linux's levels:** `[PACKAGE][DIEGRP][DIE][TILE][MODULE][CORE][THREAD]`; a level the CPU does not list takes 0 bits. Only the boot CPU's CPUID is parsed for the shifts; every other CPU's IDs come from its APIC ID: `pkg_id = apicid >> dom_shifts[PKG - 1]`, `core_id = (apicid & pkg mask) >> dom_shifts[SMT]`. Logical numbers are a unit's rank among those registered (a bitmap's weight below it).
- **Leaves, Intel:** 0x1F (types SMT 1, CORE 2, MODULE 3, TILE 4, DIE 5, DIEGRP 6), else 0xB (types 1 and 2 only), else legacy: CPUID 1 EBX[23:16] logical count with the HTT bit, CPUID 4 EAX[31:26] + 1 cores. Each subleaf: EAX[4:0] the shift to the next level, EBX[15:0] its CPUs, ECX[15:8] its type; type 0 or EBX 0 ends the list, none at subleaf 0 means no leaf. An unknown type logs `Topology: leaf 0x%x:%d Unknown domain type %u` and counts as the next level.
- **Leaves, AMD and Hygon:** 0x1F, then 0x80000026 (types SMT 1, CORE 2, CCD 3 as tile, socket 4 as die), then 0xB; else 0x80000008 ECX's APIC ID core bits (or the threads' count rounded up to a power of 2). Then 0x8000001E, whose thread count sets the SMT shift on family 0x17 and later when no extended leaf did.
- **Checks:** a subleaf 0 with shift 0 but more than one CPU is fixed (`CPUID leaf 0x%x subleaf 0 has shift level 0 but %u CPUs. Fixing it up.`); each started CPU's shifts against the boot CPU's, `FW_BUG CPU%d: Topology domain %u shift %u != %u`.
- **Lines** (prefix `CPU topo: `): `Max. logical packages: %3u`, `Max. logical dies:     %3u`, `Max. dies per package: %3u`, `Max. threads per core: %3u`, `Num. cores per package:   %3u`, `Num. threads per package: %3u`, `Allowing %u present CPUs plus %u hotplug CPUs`.

## Vectors a core [read]

- Linux's `irq_matrix` gives every core its own 256 vectors: 0x20 to 0xea are for devices (203 a core, the 16 ISA vectors pre-set), 0xeb and up are system vectors, the same on every core.
- A new interrupt goes to **the online core with the most free vectors**, then its lowest free vector. Level-triggered lines (Linux's managed interrupts too) need a vector on every core of their mask.
- Ours: `struct VectorMap` and `vectorTake`/`vectorGive` already take an array of maps, and a test checks a level line's vector is free on every core; only `bootVectors` exists.
- Linux's system vectors for cores talking to each other: 0xfd reschedule, 0xfc call function, 0xfb call function single, 0xf6 irq work, 0xec the local timer. `smp_call_function_single` queues on the target's lock-free list and sends the IPI only if that list was empty.
- **The x2APIC's ICR** is MSR 0x830: one 64-bit write, the destination's 32-bit APIC ID in the high half, no delivery-status bit to wait on; Linux fences before it (`weak_wrmsr_fence`). xAPIC needs two MMIO writes and a wait.

## Time across cores [read]

- **Linux's warp test** (`tsc_sync.c`): as a core starts, it and a core already running read the TSC in turns under a lock for 20 ms (2 ms if a sibling of the core is online); a read lower than the other's last one is a warp. With `TSC_ADJUST` (MSR 0x3b) the new core adds the warp to it and tries again, up to 3 times. A core in a package already checked skips the test. Lines: `TSC synchronization [CPU#%d -> CPU#%u]:`, `Measured %Ld cycles TSC warp between CPUs, turning off TSC clock.`, `TSC ADJUST compensate: CPU%u observed %lld warp. Adjust: %lld`.
- Skipped with `tsc=reliable` (QEMU) or a TSC marked reliable.
- **`TSC_ADJUST` at start** (`tsc_store_and_check_tsc_adjust`): a package's first core runs the test; the others take the first's value, `FW_BUG TSC ADJUST differs within socket(s), fixing all errors` once, and skip it. The boot core's non-zero value is forced to 0, `FW_BUG TSC ADJUST: CPU%u: %lld force to 0`. Each try is 20 ms (2 ms with a sibling online), the loop ending past the time or 10,000,000 reads; with `TSC_ADJUST` 3 tries, else 1. The new core's warp, or minus the old core's, is added to its `TSC_ADJUST`.
- **Kept right:** on idle entry, at most once a second, a core whose `TSC_ADJUST` changed writes it back, `FW_BUG TSC ADJUST differs: CPU%u %lld --> %lld. Restoring` once; and a timer every 10 minutes visits the next core.
- **QEMU's software CPU has no `TSC_ADJUST`:** no model lists CPUID 7 EBX bit 1, and the MSR reads 0 and drops writes. Compensation is tested on Windows only.
- **No ticks at idle** (`NO_HZ_IDLE`, Linux's default): an idle core arms no timer; `no_hz.rst` says a periodic tick drains a battery 2-3 times as fast. Ours already arms only the earliest event and halts; each core gets its own queue. An idle core is woken by an IPI, which comes with the scheduler.

## Sizes from the core count [read]

- **SLUB:** at least `4 × (fls(cores) + 1)` objects a slab (`calculate_order`, cores = `num_present_cpus()`): 16 objects for 4 cores, 24 for 16. Ours has this formula (`orderFor`), fed the cores counted.
- **Page allocator** (`zone_highsize`; corrected Dec 3): a core's list starts at `high_min`, the zone's low watermark over the node's cores, and tunes itself up to `high_max`, `managed_pages / 8` over the cores; both at least four batches. A batch is `min(managed >> 12, 64)` pages rounded to `2^k - 1`: 63 on zones of 1 GiB and up. Recomputed as cores come and go.
- **Watermarks** [`min_free_kbytes` and the split summarised, not read verbatim]: `min_free_kbytes = sqrt(16 × lowmem KiB)`, 128 KiB to 256 MiB, lowmem the pages above each zone's high watermark; split over zones by managed pages; then `low = min + max(min / 4, managed × 10 / 10000)`, `high = low + the same`.
- **[inf] The count must be known before the slab starts,** which is before ACPI's tables are read. Limine's `cpu_count` is in the hand-over, so it can be: the MADT later confirms it.

## Linux's lines and settings [read]

```
smp: Bringing up secondary CPUs ...
smpboot: x86: Booting SMP configuration:
.... node  #0, CPUs:        #1  #2  #3
smp: Brought up 1 node, 4 CPUs
smpboot: Total of 4 processors activated (19200.00 BogoMIPS)
```

- `start_secondary` per core: its CR4, exception tables, microcode, the hand-shake with the boot core, `cpu_init`, its APIC (`ap_starting`), the TSC check, `set_cpu_online` under `vector_lock`, interrupts on, its timer, then idle.
- Settings: `nosmp` (one core), `maxcpus=N` (start at most N; 0 means one), `nr_cpus=N` (the most there can ever be).

## The plan

- **Limine wakes the cores; we release them.** The kernel asks for Limine's MP feature with x2APIC, copies the list into our boot information (`src/boot/` stays the only Limine-aware folder), and checks it against the MADT, logging any core the MADT has and Limine did not start. The kernel's own trampoline (INIT-SIPI-SIPI, as Linux's) is still needed for cores taken offline and brought back, for resume from sleep and for our own loader; it replaces Limine's start of the cores (`TRAMPOLINE.md`).
- **All cores start in parallel,** as Linux's parallel bring-up: each released core finds its number in `extra_argument`, so no search and no shared stack.
- **Released before the loader's memory is reclaimed:** each core's first instructions load the kernel's page tables and its own kernel stack; the boot core gives the loader's memory to the buddy only once every core has left it.
- **Early, into a waiting room, then started** (the user's choice, Dec 2, 2026, over keeping the loader's memory to the boot's end): once the clock runs (the wait for them has Linux's 10 s timeout, and time comes only through the clock), each core moves onto the kernel's tables, its stack, GDT, TSS, IDT and GS, and spins on a flag in kernel memory; once the boot core's APIC and timers run, it says go and each core starts its own systems. Linux's two steps, arrive then wait in a `cpu_relax` loop for go (`cpuhp_ap_sync_alive`); the same waiting step serves our own trampoline later.
- **Cores not started** (`maxcpus=`, `nr_cpus=`, `nosmp`) leave the loader's memory too, then are sent INIT: the wait-for-SIPI state Linux leaves a core it never wakes, so the trampoline can bring them up later [inf].
- **Counts, Linux's** (`kernel/smp.c`, read Dec 2): `nosmp` sets `setup_max_cpus` to 0, as `maxcpus=0`; `nr_cpus=` is taken only when `0 < n < nr_cpu_ids`; `bringup_nonboot_cpus` stops at `setup_max_cpus` online. x86's `arch_disable_smp_support` turns the IOAPIC off; ours does not. Room (the lock nodes, page caches, magazines) is made for `nr_cpu_ids` cores, from the early allocator before the buddy.
- **Per-core data as Linux's section:** a `.data..percore` section in the linker script, a `PER_CORE` variable in each system's own `.c` file, read through `%gs:`; copies made once the core count is known, the boot core moved to its own. The unit-tested code keeps taking an explicit core pointer (as `mce.c`, `buddy.c` and `slab.c` do now), so the tests on Windows stay as they are; only the `kernel_*.c` glue reads `%gs:`.
- **Locks: Linux's qspinlock,** with interrupt-saving forms, unit-tested on Windows with real threads; then each shared structure in the list above under one.
- **Vectors:** a map a core; an edge line goes to the core with the most free vectors, a level line takes a vector free on all; the core is one the IOAPIC can name (APIC ID below 0xff without interrupt remapping) [inf].
- **Each core:** its GDT, TSS and IST stacks, the shared IDT, its APIC (Linux's bring-up), its timer queue and one-shot timer, its machine-check banks and poll, its random generator, its NMI state; then it halts with nothing armed.
- **Topology:** Linux's shifts from the boot core's CPUID, each core's package, die and core from its APIC ID; Linux's lines.
- **The TSC across cores:** Linux's warp test with `TSC_ADJUST`, a package's first core only, skipped with `tsc=reliable`. **A warp left parks the core** (the user's choice, Dec 3, 2026, over Linux's slower clock for all): it gets INIT; the HPET clock is a later step.
- **Sizes:** the slab's order from Limine's core count; the page caches' high mark Linux's `high_min`, the low watermark over the cores; the tuning up to `high_max` comes with reclaim (phase 5).
- **Settings:** `nosmp`, `maxcpus=`, `nr_cpus=`, as Linux's.
- **Cost grows with** the cores (a per-core copy, a few KiB each, and its stacks) and with contention on a lock, not with lock count; an idle core halts with no timer armed.
