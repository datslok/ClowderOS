# Time

Covers: `src/time/`, `src/lib/wide.h`, `src/lib/time_units.h`

The kernel's clock: the invariant TSC, its rate found at boot and refined a second later, read as nanoseconds since the kernel started; where the TSC cannot be trusted, the HPET, else the ACPI PM timer. The kernel reads time only through it (CLAUDE.md rule 8). Its timers: one queue of events a core, on the TSC deadline or the APIC timer one-shot, with no tick; without either, on one shared timer, the HPET's. The research, sources and numbers: `docs/research/TIME.md`, the HPET's `docs/research/HPET.md`. Tests: `tests/clock_test.c`, `tests/tsc_test.c`, `tests/hpet_test.c`, `tests/counter_test.c`, `tests/clock_choice_test.c`, `tests/pm_timer_test.c`, `tests/timer_test.c`, `tests/wide_test.c`, the APIC timer's in `tests/apic_test.c`, `boot-test`'s lines, `boot-nohpet-test`, `boot-hpet-clock-test` and `boot-pm-clock-test`.

## The arithmetic

- **`clockRead`** (`src/time/clock.c`): `ns = baseNs + ((cycles - baseCycles) × mult) >> 32`, the product 128 bits wide, `mult = 2^32 × 10^9 / hz` rounded. No overflow for 2^64 ns (584 years), so nothing rebases it and no tick keeps it.
- **Precision:** the rounded multiplier is off by at most half a part in `mult` (about 10^9 at 4 GHz): 2.4 GHz reads 1000 s 186 ns long.
- **A new rate** (`clockSetRate`) starts from the time the old one reached at that cycle, so time neither jumps nor goes back. The first rate sets time 0 at its cycle.
- **The inverse, `clockCycles`:** the first cycle count at which the clock reads a given time, `base + ⌈(ns − baseNs) × 2^32 / mult⌉`, one division. Rounded up, so a deadline set from it never fires before its time and at most one cycle after; checked at four rates whose multipliers round both ways.
- **Cycles before the base** (another core's TSC a little behind) read as the base, never 584 years on.
- **The latch:** Linux's cyc2ns latch, two copies of the base and multiplier behind a sequence counter. A new rate is written to the first copy while the sequence is odd, then to the second while it is even; a reader takes the copy the sequence's low bit names and retries only if the sequence moved meanwhile, relaxed atomics as Boehm's seqlock. So a reader never waits for the writer: an NMI on the writer's own core reads the copy not being written, where a seqlock would spin forever. One writer at a time. `aReadInTheMiddleOfAChangeTakesTheWholeCopy` stops the writer after each step.
- **128-bit division** goes through `wideDivide` (`src/lib/wide.h`, one `divq`): Clang would call compiler-rt's `__udivti3`, which the kernel does not link. A quotient past 64 bits saturates instead of faulting.

## The rate

`src/time/tsc.c` is pure: CPUID's values and the counters come from the caller, each counter a `struct ClockCounter` (`src/time/counter.h`, Linux's clocksource: a name, a read, a mask, a rate).

- **Exact sources first:** a hypervisor's leaf 0x40000010 (kHz, VMware's convention), then CPUID 0x15 when ECX gives the crystal (TSC = crystal × EBX / EAX). Skylake and Kaby Lake leave the crystal 0, so they are measured.
- **Measured against a reference,** as Linux's `pit_hpet_ptimer_calibrate_cpu`: the HPET when there is one (below), else the ACPI PM timer (3,579,545 Hz, 24 or 32 bits). A reference read is its count between two TSC reads, kept only when they are closer than Linux's `tsc_read_refs` limit (`tsc_khz >> 5`, 31 µs of the TSC, or `0x20000` cycles while its rate is unknown: the boot's measure, not the refinement), up to 5 tries, so an SMI or an emulation stall is thrown away. A window runs from one reference until the reference has counted its ticks, to the next, differences masked to its width so a wrap counts; three windows, the lowest rate kept, as Linux's `tsc_ref_min`. 10 ms windows, 50 ms under a hypervisor, as Linux.
- **A dead reference** (a PM timer reading all ones at the port) gives up once 10 GHz would have counted the window at the reference's own rate, so the boot goes on to the next source.
- **CPUID 0x16's base clock** is the last resort, nominal. Without any source the kernel panics.

## At boot

`src/time/kernel_clock.c`, the kernel's glue:

- **`clockMarkBoot`**, the first thing `kernelMain` does, reads the TSC: time counts from there. Lines logged before the clock starts show 0, as Linux's first lines. First, as Linux's `tsc_sanitize_first_cpu`, a boot core whose TSC_ADJUST firmware left non-zero has it forced to 0, so every read counts from the same TSC; `clockStart` then logs `[Firmware Bug]: TSC ADJUST: CPU0: <value> force to 0`. The other cores are checked against the boot core as they start (`docs/architecture/smp.md`).
- **`clockStart`**, once ACPI's tables are read and the HPET started (the FADT gives the PM timer's port and width), before the interrupts:
  - **AMD**, family 10h on and not under a hypervisor: DE_CFG's bit making `lfence` dispatch-serializing is set, and HWCR's TscFreqSel checked, Linux's `[Firmware Bug]: TSC doesn't count with P0 frequency!` without it.
  - **the PM timer checked** (below), then **the clock's counter chosen** (below);
  - **on the TSC, the rate** as above, then the clock goes to the log (`kernelLog.clock_ns`), so its own lines carry the time: `tsc: Detected 2399.987 MHz TSC, from the HPET` (or `the PM timer`) and the windows used; CPUID 0x16's base clock too when it is more than 1% off. `tsc=reliable` (Linux's name) trusts a TSC without the invariant bit, with a warning, `not invariant; trusted, as tsc=reliable says`: QEMU's software CPU never sets the bit, so every boot test but `boot-hpet-clock-test` passes it.
  - then Linux's `clocksource: Switched to clocksource tsc` (or `hpet`, `acpi_pm`).
- **`clockNow`** on the TSC is `lfence; rdtsc` (`cpuReadTsc`, Linux's `rdtsc_ordered`) straight, no call through a pointer, a multiply and a few loads; 0 before `clockStart`.
- **Cost:** reading only; idle costs nothing. Boot: three windows, 30 ms on hardware, 150 ms in QEMU.

## Which counter is the clock

`clockChoose` (`src/time/clock_choice.c`, pure), once at boot, Linux's ratings (tsc 300, hpet 250, acpi_pm 200):

- **The TSC** when trusted: invariant (CPUID 0x80000007 EDX bit 8) or `tsc=reliable`, and not `tsc=unstable`. Else `tsc: not invariant, so not the clock (tsc=reliable trusts it)` or `tsc: not the clock: tsc=unstable`.
- **Else the HPET** (below), **else the PM timer**; with none, a panic: `no clock: the TSC is not invariant (tsc=reliable trusts it) or tsc=unstable, and there is no HPET or PM timer`.
- **`clocksource=`** (Linux's `tsc`, `hpet`, `acpi_pm`) picks one when it can be used; else the best, with Linux's `clocksource: Override clocksource tsc is unstable and not HRT compatible - cannot switch while in HRT/NOHZ mode`, or our `Override clocksource %s is not available` where Linux says nothing.
- **Never switched later,** unlike Linux's watchdog: an invariant TSC is required to be the clock and a core whose TSC warps is parked (`docs/architecture/smp.md`), so the TSC never fails after boot.
- **The PM timer is checked first,** Linux's `init_acpi_pm_clocksource` (`src/time/pm_timer.c`, pure): ten rounds, each reading until the value changes, at most 10,000 reads; a step back (not a wrap below 0xfff) is `PM-Timer had inconsistent results: %#llx, %#llx - aborting.`, a still timer `PM-Timer failed consistency check  (%#llx) - aborting.`; either way it is neither clock nor yardstick. Linux waits 100 µs times the round before each; no delay can be timed before the clock, so the rounds follow each other. Its width is the FADT's, 32 bits when flagged, where Linux masks every PM timer to 24: a wrap each 20 minutes rather than 4.7 s.

## A clock on another counter

- **`clockNow`** reads the HPET or PM timer through its `struct ClockCounter` and stretches it to 64 bits (`counterRead`, `src/time/counter.c`): the last value seen plus how far the counter moved since, under its mask. The clock's arithmetic is unchanged, counting the counter's ticks; time 0 is the counter's first read, as its count since the kernel's entry is unknown.
- **The stretch, lock-free:** `last` is loaded before the counter is read and never again, so the value is never older than it; another core may move `last` past this read meanwhile, and the stretch from the older one is still right. A reader moves `last` forward by compare-exchange once it is a quarter wrap behind, so the shared line is written rarely. Right while less than a wrap passes between moves.
- **The timer's read** (`clockStartTimers`): on a counter narrower than 64 bits, an event each half wrap reads it, so an idle machine never loses a wrap: each 2.3 s on a 24-bit PM timer, 10 minutes on a 32-bit one, 150 s on a 32-bit HPET at 14.318 MHz; never on a 64-bit HPET (QEMU's).
- **Cost:** a read is the counter's, about a microsecond on the HPET (`docs/research/HPET.md`), plus a load; the wake-ups above only on narrow counters.
- **The other cores** run no warp test: their TSCs are not the clock (`clockTscReliable` says so, `docs/architecture/smp.md`).

## The refinement

Linux's `tsc_refine_calibration_work`, when the TSC is the clock and its rate was measured (`clockStartTimers`): a timer event takes a reference (the boot's reference between two TSC reads, the boot's bracket rule), comes back a second later for another, and measures the rate between them (`tscRateBetween`, wraps masked). Within 1 part in 100 of the boot's rate it is taken, from the end reference's cycle on, so time stays continuous: `tsc: Refined TSC clocksource calibration: <MHz>`. Further off, the boot's rate is kept and, unlike Linux, a warning says so. A stalled end reference starts over; a reference that did not move gives no rate. One PM tick in a second is about 0.3 ppm, one of QEMU's HPET 0.01 ppm.

## The timers

- **A queue a core** (`src/time/timer.c`), Linux's timerqueue: events in a red-black tree by deadline, the earliest kept. The hardware holds the earliest deadline and is written only when it changes; nothing queued, nothing armed. Equal deadlines run in the order queued. Cost: O(log n) to add or remove; an interrupt only when something is due.
- **The interrupt** (`VECTOR_LOCAL_TIMER`, 0xec): the EOI first, as Linux; then each event due by now runs, taken off the queue first so it may queue itself again; then the hardware is set for the next. An interrupt with nothing due (a clamped wait that ran out, a stray one) only sets it again.
- **`timerArm`, `timerDisarm`** (`src/time/kernel_timer.h`) work from any context, interrupts off around the queue; a queue a core, in its per-core data (`docs/architecture/per-core.md`).

## Which hardware

`timerChoose` (`src/time/timer_device.c`), Linux's `apic_validate_deadline_timer`, logged once:

- **The TSC deadline** when CPUID 1 ECX bit 24 is set and the TSC is the clock, as its cycles map to time only then: under a hypervisor trusted; on the Intel family 6 models of Linux's `deadline_match` (Haswell to Kaby Lake, 19 entries by stepping) only from the microcode revision it names, read from IA32_BIOS_SIGN_ID; else Linux's `[Firmware Bug]: TSC_DEADLINE disabled due to Errata; please update microcode to version: 0x52 (or later)` and the APIC timer. `TSC deadline timer available`. The deadline goes to MSR 0x6e0 in cycles from `clockCyclesAt`; 0 disarms.
- **Not required, unlike the research's plan:** an invariant TSC or an exact rate. The clock already requires invariance (or `tsc=reliable`), and Linux uses the deadline with a measured rate; requiring an exact one would take it from Kaby Lake, whose crystal CPUID leaves 0.
- **Else the APIC timer one-shot,** divide by 1 (Haiku's; Linux divides by 16): one count is the finest wait, and 2^31 counts are still 2 s at 1 GHz. Its rate is kept as counts per tick of the clock's counter (32.32 fixed point), so a refined TSC rate carries over with nothing to redo. From CPUID's hypervisor leaf 0x40000010 EBX, else CPUID 0x15's crystal (which drives it on Intel), else measured: masked, counting down from 2^32 − 1 over 30 ms of the clock's counter, each end a count between two of its reads, placed at their middle, kept when closer than the TSC's limit above or 50 µs of a slower counter's ticks (Linux's `WATCHDOG_READOUT_MAX_NS`), as 131,072 ticks would be 37 ms of the PM timer. A failed measure is tried again, three in all, as Linux's TSC calibration; then an error gives the reason (`... in 3 tries: each read at the window's start took too long`) and every core goes on the shared timer (below), as Linux turns the APIC timer off and uses another. QEMU's software CPU takes some 11 µs a count read, which a fixed 50,000-cycle limit failed under a busy host. `measured against the TSC` (`the HPET`, `the PM timer`). A count is the wait times the rate, rounded up, clamped to Linux's 0xf to 0x7fffffff; a longer wait fires early and is set again. `APIC: timer: one-shot, divide by 1, <MHz>, <source>`. Disarmed by an initial count of 0.
- **Not masked to disarm:** Linux also masks the LVT (AMD erratum 411, some Intel CPUs firing anyway); a stray interrupt here finds nothing due, so the mask's extra writes are saved.
- **The boot's check:** an event 1 ms ahead, waited for with interrupts on, given 100 ms more; `timer: lapic on vector 0xec; an event 1 ms ahead fired <µs> after its time`, else a panic, `timer: <name>: an event 1 ms ahead never fired`, as nothing could wake an idle core.
- **Every other core** (`timerStartCore`): the boot core's choice and APIC timer rate, as Linux's other cores reuse the boot CPU's `lapic_timer_period`; its own queue; nothing armed, nothing logged. Once all are up, the boot's `checkTimerCores` (`src/init/main.c`) has each arm an event 1 ms ahead and waits up to 1 s for all: `boot: timer: an event 1 ms ahead fired on each of 3 other cores`.
- **In QEMU (TCG):** no TSC deadline; the APIC timer measures within 50 ppm of QEMU's 1 GHz; the 1 ms event fires 0.6 to 1.7 ms late, emulation's cost, and up to 1.9 ms with three other cores spinning while they wait for go.

## The shared timer

When no core's APIC timer can be used (its rate not measured, or Linux's `noapictimer` or `nolapic_timer`: `Disabling APIC timer`), every core's queue runs on one timer, the HPET's comparator 0, as FreeBSD's global event timer and Linux's one-shot broadcast (`docs/research/TIMER_BROADCAST.md`). Not Linux's periodic tick for every core, which would wake idle cores.

- **The slots** (`src/time/broadcast.c`, pure): a core's queue writes its earliest deadline into its slot, one a core (`smpCores.possible`), under one lock; the hardware is re-armed only when a deadline comes earlier than what it holds. A later or emptied one leaves it, as Linux's: its interrupt finds nothing due and arms the earliest left.
- **The interrupt** (ISA IRQ 0, on the core the IOAPIC picked, usually CPU 0): each due slot emptied; the other due cores sent their own timer vector, 0xec, by IPI (Linux's `lapic_timer_broadcast`), whose handler runs their queue as if their timer had fired; then the earliest left armed, or the comparator's interrupt turned off. Its own queue runs after the lock is let go, as its next deadline takes it again.
- **The HPET's comparator 0** (`hpetEventStart`, `src/time/hpet.c`), Linux's legacy clockevent: the legacy route (channel 0 to IRQ 0, cutting the PIT's), one-shot, 32 bits, edge. Armed as Linux's `hpet_clkevt_set_next_event`: the counter read, the wait added (192 to 0x7fffffff cycles), the comparator written, the counter read again; under 128 cycles left counts as missed, as the comparator matches on equality only, so it is armed again at twice the wait, FreeBSD's way, never giving up. Stopped by turning its interrupt off, else the 32-bit comparator would match again at each wrap (43 s at 100 MHz). `timer: every core's events on the HPET's comparator 0, IRQ 0 on CPU 0's vector 0x20; others woken by 0xec`, then the boot's check as `hpet`.
- **The APIC timer** of each core stays masked: only the IPI comes on 0xec. A core's APIC ID is asked at each wake-up, as the others' are known only once they start.
- **Cost:** nothing at idle; one lock a deadline change; a walk over the slots and an IPI a due core each interrupt, grows with the cores, only on machines whose APIC timer failed. While the boot core runs with interrupts off (until it idles), every core's events wait for it.
- **Without an HPET with a legacy route, the PIT** (`src/time/pit.c`), Linux's i8253 clockevent, as its `hpet_time_init` falls back: stopped first, as firmware may leave it ticking; armed in mode 4 (0x38, once after a stop), its count low byte then high, 1,193,182 Hz, 0xf to 0x7fff ticks: 12.6 µs to 27.46 ms, so an idle machine wakes every 27 ms, a limit of the hardware. Stopped as Linux's `clockevent_i8253_disable`: mode 0x30, a count of 0, the mode again, as QEMU's PIT heeds the mode only at its next interrupt and Hyper-V's keeps firing in mode 0. So a stray interrupt after a stop finds the slots stopped and does not stop them again, which would load the count and fire anew. `timer: every core's events on the PIT, a wait at most 27 ms, ...`, the check as `pit`; a machine without a PIT fails that check.
- **Tests:** `tests/broadcast_test.c`, the HPET's arming in `tests/hpet_test.c`, the PIT's writes in `tests/pit_test.c`; `boot-noapictimer-test` (1 core, the idle wake), `boot-noapictimer-smp-test` (4 cores, each one's event by the IPI) and `boot-noapictimer-pit-test` (4 cores without QEMU's HPET).

## Idle

With nothing to run, each core halts with interrupts on (`cpuWaitForInterrupt`: `sti; hlt; cli`, as `sti` holds interrupts off one more instruction, so none is lost between the check and the halt). No tick: only a due event or a device wakes it. `test-idle` (`boot-test`) arms an event 1.5 s on and exits when it wakes the core.

## The HPET

A counter in the chipset, at least 10 MHz, read through memory: about a microsecond a read, against the TSC's 20 ns (`docs/research/HPET.md`). Found and started once at boot, before the clock.

- **Found** (`src/time/kernel_hpet.c`): ACPI's HPET table (`docs/architecture/acpi.md`), unless `hpet=disable` or `nohpet`; nothing said without one, as Linux.
- **Intel's PC10:** where MWAIT offers PC10's substates and the package C-state limit allows PC10, the HPET stops in deep sleep, so it is not used: `hpet: HPET dysfunctional in PC10. Force disabled.`, Linux's `hpet_is_pc10_damaged`; with `hpet=force` only a warning. Not under a hypervisor, whose HPET is emulated and whose MSR 0xe2 may fault, which nothing catches before `rdmsr_safe`.
- **Mapped** uncached, its 1 KiB, by the caller's `memoryMapRegisters`; taken back if refused.
- **Started** (`hpetStart`, `src/time/hpet.c`, Linux's `hpet_enable`, pure): the configuration register read up to 1000 times until it is not all ones (AMD's SB700 emulates the HPET in SMM); the period within 0.1 ns to 100 ns, else `hpet: period %u fs, outside 100000-100000000: HPET disabled` (Linux says nothing); counting and legacy routing off, each channel's enable, level and FSB bits off, bits Linux does not know warned of (`Global config: Unknown bits %#x`, `Channel #%u config: Unknown bits %#x`); the counter stopped, zeroed, started, and given 200,000 TSC cycles to move (`Counter not counting. HPET disabled`). Its rate is 10^15 over the period, truncated as Linux's.
- **Read** through its counter, `hpet` (`time/counter.h`), as one 64-bit load when it has 64 bits, which cannot tear as two halves can; else its 32, stretched as above.
- **At boot:** `hpet0: 3 comparators, 64-bit 100.000000 MHz counter` (QEMU's), Linux's `/dev/hpet` line without its interrupts, which only the shared timer uses (above); checked by `boot-test`.

## Not yet

- **Deep sleep:** only `hlt` (C1) is used; deeper C-states on CPUs without ARAT would put those cores on the shared timer around deep idle, as Linux's broadcast.
- **A comparator a core** by FSB where the HPET has one per core, with no IPI hop: not planned, as every machine we aim at has ARAT (the user's choice, Dec 4, 2026; `docs/research/TIMER_BROADCAST.md`).
