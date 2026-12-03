# Build log

When each roadmap item was built, why, what was measured, and what was tried and dropped, grouped by phase. Numbers are as measured then.

When a roadmap item is ticked off, add its story here in the same branch (at most 10 bullets a branch).

**Parts:** each at most 30 KB; when this file would pass its budget, a finished phase moves to its own part, or a long phase's first steps to a part of their own.

| Part | Holds |
|---|---|
| [docs/buildlog/phase-0.md](buildlog/phase-0.md) | The planning, and phase 0: foundations |
| [docs/buildlog/phase-1-part-1.md](buildlog/phase-1-part-1.md) | Phase 1 to logging: the docs checks, the boot hand-over, the log and the panic |
| [docs/buildlog/phase-1-part-2.md](buildlog/phase-1-part-2.md) | Phase 1 from the console on: the screen console, the settings, the symbols, the banner, the review |
| [docs/buildlog/phase-2-part-1.md](buildlog/phase-2-part-1.md) | Phase 2 to the buddy's caches: the research, the mem functions, the page tables, the per-page array, the buddy |
| [docs/buildlog/phase-2-part-2.md](buildlog/phase-2-part-2.md) | Phase 2 from the slab on: the slab, random numbers, vmalloc, the stats, the stress tests, the review |
| [docs/buildlog/phase-3-part-1.md](buildlog/phase-3-part-1.md) | Phase 3 to the faults on purpose: the USB stick, the first real boot, the GDT and TSS, the interrupt table, the fault report, the IST stacks |
| [docs/buildlog/phase-3-part-2.md](buildlog/phase-3-part-2.md) | Phase 3 from ACPI's tables to the machine checks: the MADT and FADT, the APIC and IOAPICs, the TSC clock, the one-shot timer, the NMI's entry, the machine checks |
| This file | Phase 3 from the cores on: the locks, per-core data, the cores started |

---

## Phase 3: Interrupts, time, cores

### `smp-locks` (Dec 2, 2026)

- Linux's qspinlock in `src/arch/spinlock.c`, checked line by line against Linux master's `kernel/locking/qspinlock.c` and its headers: 512 pending tries on x86, the 8-bit pending byte, `lock bts` for pending, nodes for four nested contexts, a store-release unlock. Linux swaps the tail relaxed after a write barrier; ours is acquire-release, the same `xchg` on x86.
- The interrupt flag moved from `arch/cpu.h` to `arch/interrupt_flag.h`, so the Windows tests put a fake in its place: they cannot run `cli`, and the code taking locks is now tested on real threads standing in for cores.
- The log differs from its plan (`docs/research/LOGGING.md`): one lock across the port's output would make every core wait on the slowest console, so the ring has a short lock and one core prints for all, as Linux's console lock. Its look after letting go guards a race a few instructions wide that no test can open on demand; its other two locks were each caught 10 of 10 planted out.
- The buddy's caches each got a lock, as Linux's since 5.19, so draining another core's cache as memory runs out is safe; the roadmap's later step now covers the slab's magazines only. A free claims its block by compare-exchange, so two cores freeing one block at once are caught.
- The slab's magazines stay lock-free with interrupts off, as Linux's sheaves; a class's lists and store share one lock. A slot's bit is set atomically, and the used count moved to each core, as one count would bounce a cache line between cores on every `kmalloc`.
- The kernel's page tables need no lock: a missing table is hooked in by compare-exchange, the loser's given back. The vmalloc area has one lock, and `vfree` and `ioUnmap` claim their range first, as Linux's `find_unlink_vmap_area`.
- The IOAPIC has a lock a chip, the vectors Linux's `vector_lock`, port 0x61 Linux's `nmi_reason_lock` by trylock in a loop (Linux's own loop, not a skip); the handler table only atomic pointers.
- A slab test crashed 1 run in 40: gdb showed two threads sharing one random generator, which the kernel gives each core. The test's fault; each test core now has its own.
- Twenty-two new tests (nine spinlock, two log, two buddy, three slab, two vmalloc area, one page table, one vector, one NMI, one IOAPIC), all but two on threads, seen failing: thirty-one planted bugs, twenty-eight caught every time, three races most of the time or never (4 of 5, 3 of 5, the log's retry). Every threaded test ran 50 times together without a failure.

### `per-core-data` (Dec 2, 2026)

- Linux's per-CPU section rather than FreeBSD's `struct pcpu`: each system marks its own `static` variable `PER_CORE`, so `arch/` names no higher layer's types. Clang's `__seg_gs` makes a read or `++` one `%gs:var(%rip)` instruction, checked in its assembly before building.
- One step past Linux: the section is a template in the read-only segment, never written, and the boot core runs on a copy in `.bss` from `kernelMain`'s fourth line. Linux's boot CPU writes its section early and the other cores' copies inherit those writes; ours start clean, and a plain access (a forgotten `THIS_CORE`) faults. The program headers now state their permissions, as the compiler marks the section writable.
- `perCoreStartBoot` runs after the GDT is loaded, because loading GS's null selector clears its base on Intel; `KERNEL_GS_BASE` is zeroed for `swapgs` later, as FreeBSD.
- Per core now: the NMI's state and log rings, the irq work list and its started flag, the APIC, the timer queue, the machine-check banks with their poll and drain work, the random generator, and the core number that the spinlock, page caches and magazines index by. 16 KiB a core: the NMI's rings 8.4 KiB, the banks 7.3 KiB.
- Left for stages 3 and 4, as other cores reach them: the vector map, the arrays one per core (nodes, caches, magazines), the GDT, TSS and IST stacks.
- The Windows tests cannot use GS (Windows' thread data), so a fake header makes per-core variables plain ones there, and `arch/per_core.c` stays out of the test build.
- Two boot checks, both seen failing: `boot-test`'s per-core line (GS never written: the check's write faulted on the template) and `boot-write-per-core-test` (the template moved into `.data`: the write survived). The first plant also showed a check placed before the settings hangs instead of exiting QEMU, so it moved after them.
- `docs/architecture/boot.md` was at its 20 KB budget, so its boot tests moved to `docs/architecture/boot-tests.md`, with QEMU's exit device; the hand-over stays.

### `smp-release`, stage 3: the cores counted (Dec 2, 2026)

- Limine's MP request with x2APIC: without it Limine skips any core with an APIC ID past 0xfe. Limine now turns x2APIC on itself, so `boot-test` expects Linux's `x2apic: enabled by BIOS, switching to x2apic ops`; our own enabling stays covered by the APIC's unit tests.
- The list stays in Limine's memory (no roof on its size but the machine's); the hand-over keeps the count and where the boot core is, so our numbers (the boot core 0) map to Limine's in one step. A list without the boot core, or empty, leaves the boot core alone.
- `nosmp`, `maxcpus=`, `nr_cpus=` read from Linux's `kernel/smp.c` through `gh` (the raw host refused the fetch): `nosmp` is `maxcpus=0`, `nr_cpus` taken only below the cores found. Linux's x86 `nosmp` also turns the IOAPIC off; ours keeps it.
- Room for every core counted: the lock nodes, page caches and magazines as arrays from the early allocator (768 bytes a core), each core's on its own cache lines; the slab sized by the count.
- The loader's memory is kept while cores are parked in it, until stage 4 moves them out first: reclaiming it under spinning cores would hand their code, stack and page tables to the buddy.
- Seven unit tests, five planted bugs each caught (one only once the test filter named the right test); `boot-nr-cpus-test` new.

### `smp-release`, stage 4: every core off the loader's memory (Dec 2, 2026)

- Released once the clock runs, not right after memory as first planned: the wait for the cores has Linux's 10 s timeout, and time comes only through the clock. The loader's memory is reclaimed right after, at 0.215 s in QEMU instead of 0.000.
- A released core cannot read the kernel's direct map on Limine's tables, so its start record is read only after one piece of assembly has loaded the kernel's tables and then the stack top from the record, touching no stack in between. No-execute and Linux's PAT go first, as the kernel's tables use both.
- Parked cores (`maxcpus=`, `nr_cpus=`, `nosmp`) leave Limine's memory too, onto the kernel's tables on no stack, spinning until stage 5's INIT; reclaiming under them would hand their code and tables to the buddy.
- Each started core's GDT and TSS live in its per-core copy, as Linux's; the guard-page watch list became per-core, as an overflow faults on its own core and the old list of 8 was the boot core's.
- 3 cores off Limine's memory in 3.6 ms on QEMU's 4, each checked to reach its own copy through GS, on the first boot.
- Six unit tests (the release through Limine's mailbox, the wait on a fake clock), `boot-nosmp-test` new; five planted bugs caught. A parked core never saying it arrived made `boot-nr-cpus-test` time out, since the kernel's 10 s wait equals the runner's limit; run again with 20 s, the boot named both cores lost and kept the loader's memory.
- Seen on the way: with GS never set, two cores panicking at once interleave their lines into one garbled line. Stopping the other cores on a panic is the roadmap's NMI step.

### `smp-release`, stage 5: each core started (Dec 2, 2026)

- Each core runs its own systems on go, in the boot core's order as Linux's `start_secondary`: NMI state, generator, banks, APIC, irq work, timer, the banks' poll; then it halts with interrupts on, nothing armed but the 5-minute poll. QEMU's 3 cores are online within 4 ms of go, on the first boot.
- Other cores take the boot core's choices rather than make their own: its APIC mode (a core that cannot take it panics), its xAPIC page, its timer choice and measured rate (Linux's `lapic_timer_period`). The one-time parts split out: the #MC's handler, sealed read-only after init, is set once, so a second core's `mceStart` would have faulted on it; the random seed's line is the boot core's only.
- Parked cores get Linux's INIT, assert then deassert. QEMU's monitor showed them at the reset vector (`CS=f000`, `EIP=fff0`), halted, and the started core halted in the kernel with interrupts on. The runner keeps no monitor answers, so this look is not a boot test yet.
- The MADT's check needs both lists sorted: `lib/sort.c`, Linux's heapsort (no recursion, no memory taken), so 8192 cores cost n log n rather than n².
- Linux's bring-up lines from its source: `announce_cpu`'s widths, `smpboot: ` before the configuration line, a bare `.... node` line, `smp: Brought up 1 node, 4 CPUs`. No BogoMIPS line: no delay loop to measure.
- With three cores spinning in QEMU's software CPU while they wait for go, the boot core's 1 ms timer check fired 1.9 ms late, against 0.6-1.7 ms alone.
- `#` in a Makefile expectation starts a comment: the bring-up line's `\#0` and `\#1` are escaped, as the IST line's.
- Thirteen unit tests; six planted bugs caught (sort, the columns' width, the MADT's sort, INIT's deassert, the wait's step, a core's APIC never started).

### `smp-spread`, stage 6: the topology (Dec 3, 2026)

- Explained with the rest of the step's stages; reading Linux for them showed two things missing: the topology (needed so only a package's first core runs the TSC test, as Linux's) and watermarks (the page caches' high mark). The topology became this stage; the watermarks' tuning went to phase 5 with reclaim. The research's page-cache line was wrong (`managed / 8 / cores` is Linux's ceiling, not its mark) and is corrected.
- The user chose, for a TSC warp that `TSC_ADJUST` cannot remove, to park that core rather than move every core to a slower clock (Linux's); the HPET as a second clock went on the roadmap.
- Linux's shifts rather than a table a core: any core's package is one shift of its APIC ID, so nothing is stored per core and the TSC stage can ask for any core's package before it runs.
- QEMU's AMD CPU models warn of threads without `topoext`, so the boot test runs Skylake-Client with `sockets=4,cores=1,threads=2`: the 4 present CPUs are 2 packages of 2 threads. Its log showed the wiring planted wrong at once: 4 packages and a `Firmware Bug` line a core.
- Three planted bugs first slipped through: the counts in the tests were powers of two, so an off-by-one rounded to the same bits. The tests now use 5 cores and 4 threads + 1.
- Sixteen unit tests; fourteen planted bugs caught, and the wiring's in the boot test.

### `smp-spread`, stage 7: a vector map a core (Dec 3, 2026)

- Linux's `irq_matrix` choice: an edge line goes to the online core with the most free device vectors, the lowest-numbered on a tie, and takes that core's lowest free vector; a level line still takes a vector free on every core. A walk of every map: lines are taken when a driver starts, never on a hot path.
- The boot core keeps 0x30-0x3f reserved, where the masked 8259s still might send a spurious IRQ 7 or 15; with 16 fewer free, new lines go to the other cores first.
- A core takes lines only after its own systems run, and only with an APIC ID up to 0xfe: without interrupt remapping an IOAPIC entry names its core in 8 bits.
- COM1's check moved after the other cores start, so on 4 cores its interrupt crosses to CPU 1; the handler records the core it ran on, and the line names that core, so a wrong destination shows (`routed to CPU#1 but taken on CPU#0`, seen with the destination planted wrong).
- `#` in the new expectations is `\#`: sed wrote it bare once, and the Makefile read the rest of the line as a comment.
- Eight unit tests; six planted bugs caught on Windows, two in the 4-core boot test (the wrong destination, cores never marked online).

### `smp-spread`, stage 8: the TSC across cores (Dec 3, 2026)

- Linux's tsc_sync.c's choices, with the user's for a warp left: the core is parked (INIT) instead of moving every core to a slower clock. The HPET clock is a roadmap step of its own.
- Run in the waiting room, before go: the boot core is Linux's source and gives each waiting core orders through its start (run a half, write TSC_ADJUST), so no IPI or call-function machinery is needed yet. Cores are checked one at a time, as Linux's; with TSC_ADJUST only a package's first runs, so a one-package desktop or laptop runs none.
- The boot core's TSC_ADJUST is forced to 0 in `clockMarkBoot`, before the clock's first read, so the clock never jumps; Linux does it at tsc_init.
- QEMU's software CPU has no invariant TSC (`+invtsc` is refused under TCG) and no TSC_ADJUST, so its boots run `tsc=reliable`, which skips the test. `test-tsc-sync` runs it anyway: CPU#1 and CPU#3 took about 2 ms beside a core of their package, CPU#2 20 ms as its package's first, Linux's lengths without TSC_ADJUST.
- A warp of 5,000,000 cycles planted in CPU#2's reads: measured 4,999,914, CPU#2 parked, CPU#3 then ran its own 20 ms (its package had no passed core) and passed; 3 CPUs up.
- The threaded unit tests read one shared counter as the TSC, the new core's view offset: deterministic warps on real threads. 60 repeated runs, no flake.
- Ten unit tests; ten planted bugs caught on Windows (two plants first failed to build and were replanted), and the failure path in QEMU.

### `smp-spread`, stage 9: the page caches sized by core count (Dec 3, 2026)

- Linux's sizes for each pool as a zone, read word for word from `mm/page_alloc.c`: batch `zone_batchsize`; high `zone_highsize`'s `high_min`, the low watermark over the cores, at least 4 batches; the watermark from `calculate_min_free_kbytes` and `__setup_per_zone_wmarks`. The research had taken Linux's ceiling (`managed / 8`) for its mark; corrected in stage 6.
- Linux tunes each core's mark between the low watermark's share and an eighth of the pool as the core frees and allocates; that needs the watermarks reclaim uses, so it went to phase 5 with reclaim.
- Set again at every `buddyAdd`, so the loader's reclaimed memory counts; logged once that is in. QEMU's 256 MiB: batch 15, high 620 pages on 1 core, 155 on 4. The empty pool above 4 GiB gets the floor: batch 1, high 4.
- `pcp_batch=` and `pcp_high=` default to 0 for Linux's sizes, as Linux's `percpu_pagelist_high_fraction=0`; a set value still wins.
- The cores are those that run (`started`), as Linux splits over the online CPUs; a core parked later by the TSC test is still counted, a one-core error, until hotplug recomputes them.
- Six unit tests; twelve planted bugs caught. Three first slipped through: a clamp tested at its exact edge, a value far past the other clamp, a plant too weak to change the result; the tests now sit between the edges.

### `mce-interrupts`: corrected errors by interrupt (Dec 3, 2026)

- Intel's CMCI, AMD's threshold counters and deferred-error interrupts, and Linux's storm tracking, read from Linux master (`intel.c`, `amd.c`, `threshold.c`, `core.c`, `apic.c`), FreeBSD's `mca.c` and AMD's BKDGs and OSRR: `docs/research/MCE_INTERRUPTS.md`.
- The user agreed to two differences from Linux, both so idle costs nothing: AMD's counters count to 1, not 4095 (AMD's documents: a counter counts every error its bank logs, so the bank needs no poll), and no poll timer while every bank interrupts (Linux's runs every 5 minutes polling nothing).
- Our boot starts the banks before the APIC, whose bring-up masks every LVT entry, so the interrupts are set up once the APIC runs (`mceStartInterrupts`, from `mceStartPolling`); the CMCI recheck now follows the bootlog.
- Linux's storm path writes CTL2 for any bank, which a CPU without CMCI does not have; ours writes only banks the core owns. A bank inherited mid-storm keeps threshold 1 as its own, not the storm's 32749.
- Pre-Zen AMD uses MISC0 alone: its next blocks' addresses come from firmware and need MSR reads that may fault, a new phase 4 line. Re-claiming CMCI banks on a core brought back went on the trampoline's line.
- The tests' fake APIC first held 0 in the extended LVT: Linux's check treats only a masked entry as free, so every set-up failed as firmware's bug. Real APICs hold masked entries after a reset; the fake now does too.
- clang-format cut long expected lines and Linux's `FW_BUG` line into many literals; they sit between `clang-format off` and `on` now, the two `FW_BUG` lines one helper with `%s`.
- QEMU has neither CMCI nor AMD's counters: its boots fall back to the poll (`10 banks, polled every 300 s` on each of 4 cores). The interrupts run first on the laptop (CMCI) or the dev PC (AMD's), when the user wants.
- Thirty unit tests (7 CMCI, 9 storms, 14 AMD) on fake MSRs and two fake APICs; 58 planted bugs caught. Four first slipped through: storms' errors 16 s apart (Linux's shift of the gap plus one second was not pinned down; now 15 s), no gap past 64 s, no firmware-routed deferred errors, nothing where a pre-Zen walk would wrongly reach. Tests added for each.

### `hpet-clock`: the HPET as a second clock (Dec 3, 2026)

- FRED went first by the roadmap's order, but no machine here has it and QEMU 11.1's TCG refuses it (`TCG doesn't support requested feature ... fred [bit 17]`); Bochs 3.1 emulates it. The user moved it to phase 4, beside the `syscall` entry its user half belongs with.
- The HPET by Linux's `acpi_parse_hpet` and `hpet_enable`, read in Linux master: `docs/research/HPET.md`. Read as one 64-bit load where Linux reads 32: Linux's tick catches a 32-bit wrap, we have none. Linux's PC10 check skipped under a hypervisor, whose MSR 0xe2 may fault before `rdmsr_safe`.
- One counter interface, `struct ClockCounter` (Linux's clocksource: name, read, mask, rate), for the TSC's yardstick and the clock alike. The TSC is now measured against QEMU's 100 MHz HPET, not the 3.58 MHz PM timer: one tick in the refinement's second is 0.01 ppm, not 0.3.
- The clock on the HPET or PM timer when the TSC cannot be trusted, chosen once (no watchdog: the TSC is required invariant and warped cores are parked). The TSC path stays a direct `rdtsc`, no call through a pointer.
- Narrow counters stretched lock-free. The first draft loaded the last value again after reading the counter: another core moving it past the value meanwhile would put time a whole wrap ahead. Caught while writing it; a test now has a fake core move it mid-read.
- The PM timer as the clock keeps the FADT's 32 bits where Linux masks every one to 24: a wake-up each 10 minutes rather than each 2.3 s. Linux's consistency check runs without its 100 µs waits, as nothing times them before the clock.
- The APIC timer's stall bracket was 50,000 TSC cycles; against the PM timer that would be 14 ms of a 30 ms window. Now 50 µs of a slower counter's ticks (Linux's `WATCHDOG_READOUT_MAX_NS`).
- In QEMU without `tsc=reliable`: `clocksource: Switched to clocksource hpet` on two cores, the 1 ms event 1.7 ms late, the idle wake at 1501 ms; `clocksource=acpi_pm` likewise. The half-wrap timer is not seen at boot: QEMU's counters wrap after 5,800 years and 20 minutes.
- `hpet=` splits its words at commas as Linux's; the settings code does not, which a test caught. mce's private word compare moved to `lib/value.h` for both.
- 33 unit tests (912 in all); 31 planted bugs caught. A filter matching no test name exits non-zero too, so one plant read as caught: the give-up of a stuck HPET, which no test reached; a test was added and the plant script now says when a filter matches nothing. Another plant ran against a filter missing its test, and was caught once run against it.

### `own-trampoline`: the kernel starts its cores itself (Dec 3, 2026)

- Linux, FreeBSD, OpenBSD, Managarm, Haiku, Asterinas and Limine read for how they wake cores: `docs/research/TRAMPOLINE.md`. Limine starts them one at a time with 10 ms after INIT and up to 1 s of waiting each; Linux all at once with 20 µs on modern CPUs. The user chose our trampoline for boot too, so the path cores back online and sleep need runs every boot; Limine's MP request went.
- Two pages below 1 MiB, the highest usable, and a top table below 4 GiB mapping only them; the code page's direct-map alias is read-only, and no writable alias is ever executable. Two checks in the page choice turned out redundant when no planted bug could fail them, and went.
- The climb has no stack: the boot core already checked the CPU, so Linux's `verify_cpu`, its shared real-mode stack and its lock are not needed, and every core climbs at once. Everything address-dependent lives in the data page, so the 205 bytes carry no relocations; the bytes were checked by disassembly. Each core finds itself by CPUID's APIC ID (Linux reads the APIC).
- The sender is Linux's `wakeup_secondary_cpu_via_init` event for event. One test meant to show an INIT's error is not blamed on the STARTUP guarded nothing; it now raises the error at the INIT.
- The cores are counted from the MADT, read right after the switch to our tables and before the buddy (Linux's `setup_arch` order): Limine's protocol keeps every ACPI table in its direct map from base revision 4, but pointers made there break at the switch, so it is read through our boot mappings into early-allocator pages instead. The early allocator hands out whole pages: a few KiB once.
- Woken after the boot core's APIC and before the loader's memory is reclaimed; cores not woken are sent INIT, in case firmware parked them in memory it calls usable. Primary threads, then siblings, as Linux.
- First boot through it worked: in QEMU's software CPU, `3 cores woken through the trampoline in 1228 us`. Without Limine our code turns x2APIC on itself: `x2apic enabled`. In xAPIC mode, the second core is woken through the page's ICR.
- Gone: the release from Limine's memory, the copy of its core list, the MADT-against-loader check, the parking in `cpuEnterTables`. Left for a roadmap line: MTRRs synced on each core, which Limine did and Linux's `mtrr_ap_init` does.
- 27 unit tests across the stages (932 in all, after 7 went with Limine's list); 60 planted bugs caught, four of them in boot tests (a wrong CR3, a wrong APIC ID register, the siblings never woken, the kernel half never copied).
- A flake seen once in `boot-cpu-max-test`: the APIC timer's measurement against the TSC gave up while the host was busy (each bracket past 50,000 cycles in QEMU's software CPU) and panicked; three reruns passed. It predates this branch.

### `mtrr-sync`: the boot core's MTRRs on every core (Dec 3, 2026)

- Linux, Limine, FreeBSD, OpenBSD and Haiku read: `docs/research/MTRR.md`. Linux copies on every core in one `stop_machine` once all are up, and a core onlined later alone; FreeBSD, OpenBSD and Limine each core alone as it starts. Ours copies alone as each core arrives, before it writes shared memory: no rendezvous, and earlier than Linux's boot.
- Linux's steps to the letter: `cache_disable` (CD on, `wbinvd` unless self-snoop, PGE off, TLB, the default type off with its type cleared, `wbinvd`), each register compared and written only where it differs, reserved bits ignored, then `cache_enable`. Linux's global lock guards statics; ours are the core's locals.
- The plan planted a difference on one core, as QEMU's firmware sets every core alike. The first boot showed all three of Linux's warnings without it: QEMU's INIT zeroes the MTRRs (`x86_cpu_reset_hold`, read in its source), though Intel's manual says INIT keeps them. So since our trampoline, QEMU's woken cores ran with MTRRs off (its software CPU ignores memory types). The plant went; `test-mtrr-check` copies twice, the second finding nothing.
- `mtrr=debug` prints Linux's `print_mtrr_state` word for word ("uncachable", Linux's spelling). One test value first ran on a 40-bit machine, where Linux's `+ 3` in the column width changes nothing; a planted drop of it slipped through, so the tests use 39 bits.
- AMD's TOP_MEM2 read with a plain `rdmsr` where Linux uses `rdmsr_safe`, for hypervisors not passing SYSCFG through; added to the phase-4 line for safe reads. Linux's own SYSCFG check reads it plainly on the same CPUs.
- 12 unit tests (fake MSRs, the steps' order as text); 17 planted bugs caught, 3 after tests were tightened (the width above, AMD below family 0xf for TOM2, an off-by-one in the fixed MSRs' numbers landing on the same register). 3 kernel plants caught by `boot-mtrr-test` (no copy, no call on arrival, writes dropped).

### `apic-timer-retry`: the APIC timer's measurement survives a busy host (Dec 3, 2026)

- Found by running the boot tests 4 at once: 2 of 12 suites panicked with `its rate could not be measured against the TSC`, the flake `boot-cpu-max-test` showed once alone. A throwaway diagnostic, 16 QEMUs at once: both failures were the window's start read stalled 5 times in a row.
- The cause: in QEMU's software CPU a read of the APIC timer's count takes a median 47,000 TSC cycles (11 µs at 4.2 GHz), just under our fixed 50,000-cycle bracket; 116 of 304 reads went past it under load, the widest 318,000.
- Linux's source read (`arch/x86/kernel/tsc.c`, `apic/apic.c`): `tsc_read_refs` now allows `tsc_khz >> 5` cycles (31 µs), or `0x20000` before the rate is known; 50,000 was its older `SMI_TRESHOLD`. `pit_hpet_ptimer_calibrate_cpu` tries three times. `calibrate_APIC_clock` reads without a bracket over 100 ms, and on failure turns the APIC timer off and uses another; it never panics.
- Now: Linux's limit in one function for both the TSC's calibration and the APIC timer's, the APIC timer's measurement tried three times, and the panic, with no other timer to fall back on yet, names its reason.
- Checked: 160 boots, 16 at once, none failed (before, 4 of 160).
- 6 unit tests; 4 planted bugs caught. Not planted: the refinement's known rate (kernel glue, not reachable from the Windows tests).

### `parallel-boot-tests`: the boot tests several at once (Dec 3, 2026)

- Each boot test was already independent (its own folder, serial log and QMP port; the firmware read-only), so `make boot-tests` became one make target a test under `-j -O`; the `&&` chain and its fixed `--progress 5/40` numbering went.
- The window's bar counts boots as they end: each claims the first free place by creating `build/boot-places/<n>` exclusively, atomic in the file system, so no lock and no shared number.
- Measured, 40 tests, 16 hardware threads: 106 s one at a time, 54 s at 2, 31-37 s at 4, 24 s at 6, 21 s at 8. The default is half the hardware threads (`nproc`), so a smaller machine runs fewer.
- The first runs at 4 failed 2 of 12: the APIC timer's measurement, not the tests; fixed first on `apic-timer-retry`. After it, 14 runs at 4, 6 and 8 passed.
- 4 runner tests; 3 planted bugs caught (a place claimed without the exclusive create, every place handed out past the total, a total of 0 accepted).
- `boot-tests-four`: watched in Task Manager, 8 at once took every hardware thread near full for 20 s, not the half expected; at 4, about four, the rest mostly free, for 30 s. The user chose 4, for room to do other things.

### `nmi-cores`: NMIs across cores (Dec 3, 2026)

- Linux master's `panic.c`, `smp.c`, `process.c`, `nmi_backtrace.c` and `mce/core.c` read: `docs/research/NMI_CORES.md`, its own file as `NMI_MCE.md` was near its budget.
- Stage 1, the stop: before it, two cores panicking at once shared one depth count, so the second's panic printed as a panic in the panic. The first core now owns it (Linux's `panic_cpu`), and stops the others before writing a line: Linux's lines wait in a lockless ring until the stop, ours print as written, so the order moved, not the lines. `Shutting down cpus with NMI` is written after the call trace, where Linux's ring has it.
- The test needed a core deaf to the stop vector: a one-shot timer event on CPU 1 that never returns. The NMI took it after the full second, as Linux's; the three halted cores stop at once.
- 16 unit tests, 10 planted bugs caught (two plants first failed to build, one test could not tell a bit past the map's end from the end itself); 4 kernel plants caught by the three boot tests.
