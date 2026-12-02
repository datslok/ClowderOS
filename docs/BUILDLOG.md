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
| This file | Phase 3 from ACPI's tables on |

---

## Phase 3: Interrupts, time, cores

### `acpi-tables` (Dec 2, 2026)

- Research first (`docs/research/ACPI.md`): uACPI in full needs about 43 kernel functions (a clock, sleeping semaphores, PCI configuration, the SCI's interrupt) and its table-only mode would duplicate our own code, so it moved to phase 6, before PCI, by the user's go; this step reads the static tables ourselves.
- Limine's RSDP joins the hand-over as a physical address: from base revision 4 Limine gives it in its own direct map, and ours holds RAM only.
- `ioMap` takes flags as Linux's `ioremap_prot`: a memory type and `PAGE_WRITE` only where the kernel writes. Firmware's tables are mapped read-only and write-back; the screen asks for `PAGE_WRITE`.
- The RSDP is refused on a bad signature or checksum, as every kernel read refuses it; a bad table checksum only warns, as Linux, FreeBSD and uACPI, so firmware that boots elsewhere boots here. Lengths are always checked, with a 16 MiB roof on any table.
- Where ACPICA keeps a broken XSDT, we fall back to the RSDT the firmware also gave. `acpi=` takes Linux's `force`, `off` and `rsdt`; QEMU under OVMF gives both roots, and `boot-settings-test` boots on the RSDT.
- QEMU's tables log as Linux logs them under OVMF, the XSDT's empty creator field included (`(v01 BOCHS  BXPC     00000001      01000013)`).
- Twenty-one tests; fifteen planted bugs each failed one, two only after a fix: a kept null entry was dropped later with a warning, so the count still matched (the test now refuses the warning), and the first revision-0 plant changed nothing, as the XSDT is read only from revision 2. A missing RSDP request failed `boot-test`.

### `acpi-madt` (Dec 2, 2026)

- The MADT read into our own structs (CPUs, IOAPICs, overrides, NMI sources, local NMI pins), its lines matching Linux's line for line in QEMU, read from Linux's `arch/x86/kernel/acpi/boot.c` and `drivers/acpi/tables.c`.
- Checked whole before any pass: no entry past the end, none shorter than its type's structure, none of length under 2. A zero length loops Managarm's, SerenityOS's and the `acpi` crate's walks forever; its plant here hung the tests, the hang counted as caught.
- Linux's CPU rules: Online Capable only from ACPI 6.3 (the FADT's version), disabled entries counted only under a hypervisor before that. QEMU sets CPUID's hypervisor bit, so `-smp 4,maxcpus=8` shows `Allowing 4 present CPUs plus 4 hotplug CPUs`; with the rule inverted, `boot-smp-test` fails.
- Overrides keep the firmware's flags: Linux applies its fixes (IRQ 0's trigger, the SCI's flags) when it routes, so they go to the IOAPIC's step.
- A new console is first sent every line still in the ring, so a test's 8 KiB collector filled with earlier tests' lines and three ACPI table tests failed only in the full run. `collectFromNow` in `tests/log_helpers.c` empties the collector after the console joins.
- The runner's `--smp`: a count and `key=count` pairs only reach QEMU.
- Sixteen tests (fourteen MADT, two runner); twenty planted bugs each failed one. "x2APIC entries below 0xff kept" passed at first, as the test's x2APIC IDs repeated the local ones and the repeat check hid the rule; an x2APIC entry with an ID of its own now catches it.
- The MADT's lines pushed `boot-screen-test` past its 50 rows: 50 lines from the banner to `test-screen: drawn`, the banner scrolled off. The screen test now runs right after memory starts, its last lines memory's stats, so every system started later stays off its screen.

### `acpi-fadt` (Dec 2, 2026)

- The FADT read into our own struct (DSDT and FACS addresses, SCI, boot flags, fixed flags, the PM timer's port, the reset register) by ACPICA's rules, from Linux's `tbfadt.c`, `tbdata.c`, `utcksum.c` and x86's `acpi_parse_fadt`, read fresh for this stage.
- Read where the root's list reaches it, as `acpi_tb_parse_fadt`, so the DSDT and FACS lines follow FACP in QEMU's log as in Linux's, and `PM-Timer IO Port: 0x608` comes before the MADT's lines. The list gets room for the three tables a FADT can name.
- Only the length is trusted: a zeroed 276-byte copy, so a short FADT reads as zeros; boot flags cleared up to ACPI 2.0's length. x86 Linux's revision cut-off is 3 (`FADT2_REVISION_ID`), not 2 as the name suggests.
- Linux lists both FACS addresses even when equal, as its duplicate check is off at boot; the FACS used is the 32-bit one, ACPICA's default since resume failed from the 64-bit one on some machines. The FACS has no checksum and none is checked; its line has no brackets.
- The PM timer's block alone is converted (32-bit into 64-bit, the mismatch, length and default-width warnings): the PM1 and GPE blocks are uACPI's in phase 6. `acpi_force_32bit_fadt_addr` is left out until a machine needs it.
- `lib/bytes.h` holds the little-endian loads the MADT had to itself; `logBiosWarning` prefixes ACPICA's `ACPI BIOS Warning (bug): `. `onlineCapableHolds` reads the parsed version instead of peeking at byte 131.
- Sixteen tests (eleven FADT, five list); twenty-three planted bugs each failed one, three after fixing the plant: two left a name unused, so `-Werror` stopped the build, and one swapped a list entry with itself.

### `apic-local` (Dec 2, 2026)

- Research first, four parts at once (`docs/research/APIC.md`, `docs/research/TIME.md`), and the step split into four stages. The user's go: the invariant TSC required (unless `tsc=reliable`), and the clock interface moved into this step from a later line.
- x2APIC whenever the CPU has it, FreeBSD's policy, where Linux on bare metal waits for the IOMMU's interrupt remapping; xAPIC kept behind the same register table for Ryzen 1000 and 2000 and DMAR opt-outs, as Intel is dropping xAPIC and some firmware locks x2APIC on.
- The choice and the bring-up are pure over `struct ApicOps`, so the tests run Linux's `setup_local_APIC` order on a fake APIC that records every write, ends the highest vector at each EOI and latches the ESR.
- LINT pins from the MADT's NMI entries (FreeBSD's way), on the boot core only (Linux's default), where Linux hard-codes LINT1.
- The test build's fake ports moved to `tests/fake_ports.c`, routing to the UART and a new fake pair of 8259s.
- QEMU's default CPU gained `+x2apic`; `boot-xapic-test` boots with `nox2apic`. Both passed on their first boot, and `boot-cpu-max-test` and `boot-smp-test` too.
- The self-IPI check first proved only that the interrupt came; with the handler's EOI planted out the boot still passed, so it now reads the in-service bit back and panics if the interrupt was never ended.
- Forty-six tests (thirty-two APIC, five dispatch, six 8259, three DMAR) and the runner's CPU test changed, seen failing first; seven planted bugs each failed one, one after fixing the plant: removing the fallback left a name unused, so `-Werror` stopped the build.

### `apic-ioapic` (Dec 2, 2026)

- The IOAPIC pure over a register table, as the local APIC, so Linux's `mp_register_ioapic` checks and `clear_IO_APIC` run on a fake chip that keeps the remote IRR read-only and clears it on an edge write or a matching EOI.
- Linux's registration code read again before building: the research said the chip's own ID wins on 64-bit; `io_apic_unique_id` keeps the MADT's when free. Corrected in `docs/research/APIC.md`.
- Two departures from Linux, both stricter: a GSI range around another is refused (Linux checks only the new range's ends), and an ID that does not take is a warning, not a `BUG_ON`.
- The chips are `kmalloc`'d for the MADT's count, not Linux's fixed 128.
- Vector maps a core from the start, with "free in every map passed" for level lines (Managarm's warning about shared vectors and broadcast EOIs); 0x80 kept out for 32-bit programs' `int 0x80`. One map until the other cores start; the cores' roadmap line now names the maps and the IOAPIC's lock.
- The ISA table's reserved-flag warnings come once at build time, where Linux warns at each use.
- COM1's transmitter-empty interrupt proves a line end to end; a missing interrupt is an error line, not a panic, as the kernel runs on polled. It passed on its first boot, x2APIC and xAPIC; with the unmask planted out the boot test failed on `never came`.
- Forty-five tests (thirty-eight IOAPIC, four vector maps, three serial), seen failing: forty-three planted bugs each failed one, six after fixing the plant: four left a name unused, so `-Werror` stopped the build; one tested the wrong path (on an old chip the clearing path's final edge write clears the IRR itself, so the trigger flip is tested through `ioApicEndLevel`); and one vector test gave the same answer with one map as with two, so it was strengthened.

### `runner-progress` (Dec 2, 2026)

- The user asked why the test window sat silent after the bar: only `tests.exe` wrote to the window's screen (`CONOUT$`); the checks and the 26 boot tests printed to the log alone, for a minute or two.
- The same way out for the rest: `tools/window.py` writes a line to `CONOUT$`, nothing without a window or off Windows (where `CONOUT$` would be a new file). The checks announce themselves; each boot ends with a line in the bar's look, its place given by make (`countTo`, numbers in make alone, no shell).
- Copying all of make's output to the window was the other way; it would have buried the bar under hundreds of compile lines.
- Six tools' tests (three each), seen failing: eight planted bugs each failed one, one after fixing the test: with the boot mocked the real time is about 0.0 s, so a planted 0 passed; the test now fixes the clock.

### `tsc-clock` (Dec 2, 2026)

- The clock: the TSC read as nanoseconds since the kernel's entry, by one 128-bit multiply and a shift of 32, so no tick or rebase is ever needed (2^64 ns is 584 years). The base and multiplier sit behind a sequence counter, so stage 4 can refine the rate with time carrying on, neither jumping nor going back.
- The rate's maths is pure, so the tests run Linux's calibration on a simulated machine: a TSC, a PM timer counting the same time, a read's cost, SMIs where wanted. Measured within 200 ppm at 1.8, 2.4 and 3 GHz, across both widths' wraps.
- 128-bit division by `divq` (`src/lib/wide.h`): Clang turns it into a call to compiler-rt's `__udivti3`, which the freestanding kernel does not link; seen before any build failed.
- CPUID 0x16's base clock is the last resort, not only the plausibility check the research planned: with no PM timer (hardware-reduced ACPI) and no crystal, a nominal rate the timer can refine beats a panic. Linux does the same on Skylake.
- AMD's two checks from Linux came along: `lfence` made dispatch-serializing (DE_CFG), so `lfence; rdtsc` is ordered, and HWCR's TscFreqSel warned about.
- In QEMU (TCG): the rate from the PM timer over three 50 ms windows (QEMU's hypervisor bit gives Linux's longer windows) came within about 100 ppm of the host's nominal rate; the boot reaches the interrupts at 0.21 s.
- The clock's own lines are logged after it goes to the log, so they carry the time too; the panic screen's test now reads `] Call trace:`, as the panic's lines are no longer at 0.
- Twenty-one tests (six clock, eleven rate, two division, the settings tables, `boot-untrusted-tsc-test`), seen failing: fourteen planted bugs each failed one, four after fixing the plant: two left a name unused, so `-Werror` stopped the build; two tests passed with their bug, so the rounding test now reads 1000 s at 2.4 GHz, and a new one stalls one window's last reference to check the lowest window is kept.

### `timer-oneshot` (Dec 2, 2026)

- One queue of timer events a core, in the red-black tree the vmalloc area already uses (Linux's timerqueue): the hardware is written only when the earliest deadline changes, so a later event costs no write and an idle core no interrupt. A single deadline a core was the simpler way; the clock's refinement and the boot's checks already needed two events, and the scheduler will need many.
- The TSC deadline or the APIC timer one-shot, chosen as Linux does, with its errata table of 19 microcode revisions checked against `deadline_match` and `intel-family.h` in Linux's master. The research's plan also asked for an invariant TSC with an exact rate; Linux asks neither, and an exact rate would have taken the deadline from the test laptop, whose Kaby Lake crystal CPUID leaves 0.
- The APIC timer's rate kept as counts per TSC cycle, not Hz: the refinement then changes only the clock, and the timer follows with nothing to redo.
- `clockCycles`, the clock's inverse, by a division rounded up rather than a second multiplier: a multiplier rounds, so a deadline could read a few hundred ns early after 1000 s and fire twice; the division is exact, the first cycle reading the time.
- In QEMU (TCG) it passed on its first boot: the APIC timer measured within 50 ppm of QEMU's 1 GHz, the 1 ms check fired 0.6 to 1.7 ms late (emulation), and the refinement a second on stayed well within 1%. The boot now ends halted with interrupts on, no tick; `test-idle` proves the timer wakes it, adding 1.5 s to `boot-test` alone.
- The heredoc trap of `.claude/rules/tooling.md` struck once more: a Python edit of the Makefile lost its line-end backslashes, and the edit's own check refused it before writing.
- Thirty-one tests (twenty-two timer, three clock, three refinement, three APIC timer set-up), seen failing: twenty-six planted bugs each failed one, four after fixing: two plants left a name unused, so `-Werror` stopped the build; one hit code its test does not guard; and one test was missing, a timer running out mid-window, now `aTimerThatRanOutGivesNoRate`. A fifth plant changed nothing (`<` for `<=` at the clock's base reads the same) and was dropped. A timer planted dead panicked `boot-test` with `an event 1 ms ahead never fired`.

### `nmi-entry` (Dec 2, 2026)

- Linux's nested-NMI entry in our own assembly: the flag and two frame copies on the NMI's IST stack, a nested NMI only pointing the running one's return at `nmiRepeat`. The simpler kernels' way (FreeBSD, OpenBSD, Managarm: no fault in NMI code, ever) would have barred perf's user call stacks and breakpoints in NMI code later.
- The entry is assembly ending in IRET, which the Windows tests cannot run, so its unit tests became a boot test: the handler sends itself a second NMI and runs an IRET to itself (FreeBSD's hwpmc trick, not the breakpoint the plan named, which would have needed a #BP that returns). With the flag's check planted out, the boot hung right after the timer: the nested NMI wrote over the running one's stack.
- An NMI may not write the log, which it may have interrupted: its lines go to a deferred log of two rings, copied by irq work (Linux's irq_work, a lock-free list and a self-IPI on 0xf6) once it returned. A panic copies them first.
- The research missed one hazard: the clock read was a seqlock, so an NMI on a core changing the rate (the refinement at 1 s) would have spun forever. Now Linux's latch, two copies, and a reader never waits.
- Two more found while building: the NMI's gate moves to its own entry in one 8-byte store, so an NMI never takes half a gate; and the xAPIC's self-IPI no longer writes the ICR's destination, as Linux's, so an NMI's raise leaves an interrupted sender's alone.
- QEMU's port 0x61 reads 0x10 or 0x30 (timer bits), so the boot test matches around the reason. QEMU's monitor `nmi` reaches the kernel through LINT1; the runner sends it once the boot says it waits (`--monitor-when`).
- Thirty tests (twelve NMI, four deferred log, three irq work, three rate limit, the clock's latch, the gate's move, the xAPIC shorthand, two runner, three boot), seen failing: thirteen planted bugs each failed one, two after fixing the plant, which left a name unused, so `-Werror` stopped the build.

### `mca-poll` (Dec 2, 2026)

- The machine-check banks set up on each core in Linux's order, read again from Linux's master before the code: the vendor's set-up (SMCA's McaX) comes before the leftovers are logged, which the research had the other way round. CR4.MCE is now set: a machine check panics through the exception table instead of shutting the core down.
- Three corrections to the research: the bank 0 quirk in Linux's `core.c` is AMD's K7, 32-bit, so never ours; the bootlog is off on AMD before family 0x11 and Intel before the Core Yonah, so QEMU's `qemu64` (AMD family 15) has none; `round_jiffies` rounds down only under a quarter second past, not to the nearest.
- Intel's pre-Nehalem bank 0 (CTL reserved, SDM 18.3.2.1) is kept from the SDM and FreeBSD, as Linux's `intel.c` was not read: a Core 2 is a 64-bit CPU the kernel could meet.
- A new folder, `src/mce/`, at layer 8 beside `sched/`: the poll needs the kernel's timer, so it sits above `time/`; nothing else moved.
- `mce=` needed a new setting type, a handler for each word, as Linux's `__setup`: its words add up (`mce=dont_log_ce mce=nobootlog`), which "the last wins" cannot say. `mce.check_interval=` is ours, as Linux's is a sysfs file; the boot test polls each second with it.
- The poll writes the log directly, from the timer's interrupt, as the TSC refine does; the #MC's lines will go through the deferred log. The rate-limited write moved from `nmi.c` into the log (`logWriteLimitedTo`) for both.
- QEMU's monitor `mce 0 1 0x9000000000000000 0 0 0` puts a corrected error in bank 1; the poll at 2.000 s logged Linux's four lines, the signature (`60fb1`) and microcode (`1000065`) as the unit tests had them.
- Twenty-two tests (twenty machine-check, a settings handler, a boot test); forty-two planted bugs each failed one: four plants first left a name unused and stopped the build, one (a PADDRV bank taking poison as usable) passed until a test case was added. The boot test hung and timed out with the poll never armed, or with one bank only.

### `mce-handler` (Dec 2, 2026)

- The #MC handled as Linux's `do_machine_check`, its grades `severity.c`'s, both read from Linux's master before the code: AMD's short chain of checks, Intel's table of rules, the first match winning. The research's summary of the table was right but too short to build from.
- Intel's table keeps Linux's memory-failure rules, so taking pages off in phase 4 changes no grade; its two SEAM rules (inside a TDX guest) are left out, as this kernel is no TDX host. An action-required error from user mode panics until processes exist; its handling went on the roadmap.
- The #MC keeps whole records, as Linux's pool, not lines in a deferred log as the plan said: the poll's rate limits and the records' printing then stay outside the #MC, and a panic prints the records in Linux's `mce_panic` order. A ring of 64 a core, one an #MC bank, needs no lock: only the #MC fills it, only irq work empties it.
- `irq/` is below `mce/`, so the exception code calls the #MC's handler through a pointer the boot sets, read-only once the boot seals its data, as the IDT.
- Intel's broadcast #MC is decided as Linux's Monarch decides it with one core, so its messages are Linux's (`Fatal machine check`, `from unknown source`); the rendezvous waits for the SMP step.
- Three boot tests through QEMU's monitor: a PCC error panics `Fatal local machine check` with Linux's lines and RIP named; two deferred errors in a row survive, which QEMU allows only if MCIP was cleared; on a Skylake, an action-optional error is logged by irq work. With the MCG_STATUS write planted out, QEMU died at the second #MC.
- Linux's first look stops at the first fatal bank, marking only the banks before it valid, so banks past it are never scanned: a unit test of mine assumed otherwise and was rewritten.
- Seventeen tests (fourteen machine-check, three boot), seen failing: twenty planted bugs each failed one, after four plants were rewritten (they left a name unused, so `-Werror` stopped the build) and two cases added (a kept error left alone; an unsignalled error not cleared).

### `mce-events-logged` (Dec 2, 2026)

- "Machine check events logged" now once a record, as Linux master's `mce_log` (a plain `pr_info`); the twice-a-minute limit came from older kernels' `mce_notify_irq`, which master no longer has. The bootlog's records go without the line, queued as Linux's `MCP_QUEUE_LOG`.
- Two tests changed first and seen failing (2 lines instead of 3; the line printed for a bootlog record).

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
