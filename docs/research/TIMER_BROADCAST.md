# A timer to fall back on: one shared timer for every core

When the APIC timer cannot be used (its rate cannot be measured, or a setting turns it off), each core still needs something to wake it for its next event. From Linux, FreeBSD, Haiku, Managarm and Asterinas. Written Dec 4, 2026, before the code. The APIC timer and the TSC deadline: `TIME.md`; the HPET as a counter: `HPET.md`.

Tags: **[read]** is stated in a source, **[inf]** is our inference, **[unverified]** was recalled or second-hand.

## Sources

- Linux (torvalds/linux master, Dec 2026): `arch/x86/kernel/apic/apic.c`, `kernel/time/tick-broadcast.c`, `tick-common.c`, `tick-oneshot.c`, `clockevents.c`, `arch/x86/kernel/hpet.c`, `arch/x86/kernel/i8253.c`, `drivers/clocksource/i8253.c`, `arch/x86/kernel/time.c`.
- FreeBSD (main): `sys/kern/kern_et.c`, `kern_clocksource.c`, `sys/x86/x86/local_apic.c`, `sys/dev/acpica/acpi_hpet.c`, `acpi_hpet.h`, `sys/x86/isa/clock.c`.
- Haiku (master): `src/system/kernel/arch/x86/arch_timer.cpp`, `timers/x86_apic.cpp`, `x86_hpet.cpp`, `x86_pit.cpp`. Managarm (master): `kernel/thor/arch/x86/pic.cpp`, `hpet.cpp`. Asterinas (main): `ostd/src/arch/x86/timer/mod.rs`, `apic.rs`.

## Linux [read]

- **The APIC timer's clockevent** starts as a dummy: `lapic_clockevent` has `CLOCK_EVT_FEAT_DUMMY` (with PERIODIC, ONESHOT, C3STOP; rating 100), cleared only when calibration succeeds or the TSC deadline is used. With ARAT, C3STOP is cleared and the rating is 150.
- **Calibration fails** with `APIC frequency too slow, disabling apic timer` (a period under 1,000,000/HZ) or `APIC timer disabled due to verification failure` (its periodic ticks against jiffies off by more than 2 in 100 ms). `noapictimer` and `nolapic_timer` set `disable_apic_timer`: `Disabling APIC timer`.
- **Then** (`setup_boot_APIC_clock`): on more than one possible CPU the dummy is still registered on each, as a placeholder that receives the broadcast on `LOCAL_TIMER_VECTOR` (0xec); on one CPU nothing is registered, and the global device serves it directly ("No broadcast on UP !").
- **The broadcast device:** the HPET's channel 0 ("hpet", rating 50, legacy replacement route: channel 0 to IRQ 0, channel 1 to IRQ 8) when the HPET has legacy routing, else the PIT ("pit", rating 0). `tick_check_broadcast_device` refuses dummy, per-CPU and C3STOP devices, else the higher rating.
- **A dummy forbids one-shot mode:** `Clockevents: could not switch to one-shot mode: lapic is not functional.`, then `Could not switch to high resolution mode on CPU %u`. Every CPU stays on a periodic HZ tick, no NOHZ: the global device's IRQ 0 handler (`tick_handle_periodic_broadcast`) takes `tick_broadcast_lock`, runs its own CPU's tick directly (after dropping the lock), and sends the others 0xec by `__apic_send_IPI_mask` (`lapic_timer_broadcast`).
- **One-shot broadcast** exists only for working APIC timers that stop in deep C-states (C3STOP, no ARAT): a CPU entering deep idle puts its next event into `tick_broadcast_oneshot_mask` and arms the broadcast device if earlier than its event (`tick_broadcast_set_event`). `tick_handle_oneshot_broadcast` walks the mask: CPUs due by now are woken (itself directly, the others by IPI), the rest's minimum is armed next. Its comment: "The global event did not expire any CPU local events. This happens in dyntick mode, as the maximum PIT delta is quite small." With neither a broadcast nor a wakeup device, deep idle is refused (`-EBUSY`).
- **Where the interrupt goes:** the boot CPU (`cpumask_of(boot cpu)`, `IRQF_NOBALANCING | IRQF_TIMER`); routing follows the next CPU only for `CLOCK_EVT_FEAT_DYNIRQ` devices, which no HPET or PIT device sets [read, by grep].
- **Cost in the comments:** "Broadcast support for broken x86 hardware"; one global raw spinlock taken on each broadcast interrupt and each idle entry and exit; one CPU takes every interrupt and IPIs the rest [inf: grows with the cores].

### The HPET as an event device [read]

- **Channels:** `((id & HPET_ID_NUMBER) >> HPET_ID_NUMBER_SHIFT) + 1`. One-shot mode: `HPET_TN_PERIODIC` cleared, `HPET_TN_ENABLE | HPET_TN_32BIT` set; every comparator runs in 32-bit mode.
- **Arming** (`hpet_clkevt_set_next_event`): the counter read, the delta added (32 bits), the comparator written, then `res = (s32)(cnt - hpet_readl(HPET_COUNTER)); return res < HPET_MIN_CYCLES ? -ETIME : 0;`. Why: the comparator matches on equality only; a write can land "up to two HPET clock cycles" late on some chipsets (ATI, ICH9, 10), and an NMI or SMI can fall between the read and the write. `HPET_MIN_CYCLES` 128; `HPET_MIN_PROG_DELTA` 192 (128 + 64) the least delta, 0x7FFFFFFF the most: 13.4 µs and 150 s at 14.318 MHz.
- **On -ETIME** (`clockevents_program_min_delta`): 3 retries with the least delta, then the least delta raised (5 µs first, then ×1.5) with `CE: %s increased min_delta_ns to %llu nsec`, up to 1/HZ: `CE: Reprogramming failure. Giving up`. A delta is never under 1 µs ("Deltas less than 1usec are pointless noise").
- **Per-CPU channels:** without ARAT and with `HPET_TN_FSB_CAP` channels free, one a CPU up to the possible count, rating 110 (above the non-ARAT APIC timer's 100), its MSI bound to that CPU; `%d channels of %d reserved for per-cpu timers`. Skipped with ARAT or `hpet_msi_disable`.
- **PC10:** on Intel with PC10 enabled the HPET stops counting: `HPET dysfunctional in PC10. Force disabled.` (kept with `hpet=force`). Our HPET code does the same (`HPET.md`).

### The PIT [read]

- Used only when the APIC needs it (`apic_needs_pit`: no APIC, no ARAT, `disable_apic_timer`, no measured period), else stopped. HPET first: `if (!hpet_enable()) { if (!pit_timer_init()) return; }`.
- "pit", rating 0; one-shot is mode 4 (`outb_p(0x38, PIT_MODE)`), the count written low byte then high under `i8253_lock`; 1,193,182 Hz, 0xF to 0x7FFF counts: 12.6 µs to 27.46 ms. "On SMP systems it can be solely used for the global tick."

## FreeBSD [read]

- **Event timers by quality,** the best free one chosen (`et_find`), else `panic("No usable event timer found!")`: APIC timer 600 with ARAT, 100 without (and `ET_FLAGS_C3STOP`, which keeps the CPU out of C3); HPET 450, 550 with a comparator a CPU, 350 as one global timer on 8 or more CPUs, 10 less without periodic mode; i8254 100. `hint.apic.0.clock=0` removes the APIC timer. No "calibration failed" fallback: its only failure is `panic("lapic: Divisor too big")`.
- **HPET comparators' interrupts:** the legacy route on request, else FSB (MSI), else a free IOAPIC line from the allowed mask, which is forced empty in any VM: "Neither QEMU nor VirtualBox report supported IRQs correctly ... Legacy_route mode works on both". Per-CPU only when the MSI-capable comparators number at least the CPUs.
- **Arming** (`hpet_start`): counter read, comparator written as `now + fdiv`, counter read again; `if ((int32_t)(now - t->next + HPET_MIN_CYCLES) >= 0) { fdiv *= 2; goto restart; }`, with `HPET_MIN_CYCLES` 128 ("Period considered reliable"); the least period 2 × 128 cycles; 32-bit comparators, wrap-safe signed differences.
- **The global timer forwarded** (`kern_clocksource.c`): each CPU keeps its `nextevent`; a global timer is armed for the earliest over all CPUs (`getnextevent`), under one lock, `et_hw_mtx`. The interrupt's CPU walks every CPU: each due one has its `nextevent` pushed 1 s ahead (not counted twice) and, if not itself, is flagged; it runs its own events, then sends `IPI_HARDCLOCK` to the flagged ones, which recompute their next event and re-arm the shared comparator for the new minimum.
- **Idle:** ticks skipped while idle (`cpu_idleclock`), except the first CPU's few to keep the timecounter from wrapping.

## The others [read]

- **Haiku:** timers by priority (APIC 3, PIT 1, HPET 0), the first whose `init` succeeds, else `panic("No system timers were found usable.\n")`. The HPET only without an APIC, one global legacy-routed comparator, "TODO: Fix HPET in SMP mode"; no arming check (`MIN_TIMEOUT 3000` µs). Nothing forwarded to other CPUs.
- **Managarm:** always the APIC timer (TSC deadline or one-shot); the HPET only a clock ("We do not use HPET to provide timer interrupts anymore").
- **Asterinas:** "TODO: Currently, we only enable per-CPU APIC timers. We may also need to enable a global timer, such as a PIT or HPET."

## Our plan

- **When:** the APIC timer's measure fails, or Linux's `noapictimer` / `nolapic_timer`. Instead of the panic, every core's queue (`time/timer.h`) runs on a broadcast device; the queues, their events and VECTOR_LOCAL_TIMER's handler stay as they are.
- **FreeBSD's one-shot global timer, not Linux's periodic tick** (rule 13): Linux's dummy keeps every core ticking HZ times a second, idle or not, and loses high resolution. Ours keeps the earliest deadline of all cores armed, so idle costs nothing, and events keep their precision.
- **The broadcast, pure** (`time/broadcast`): one slot a core, its next deadline or none, under one spinlock with interrupts off. A core's device `program` writes its slot and re-arms the hardware when the earliest changes; `stop` empties it. The interrupt walks the slots: a due slot is emptied; the interrupt's own core runs its queue directly, the others are sent 0xec by IPI and re-program their slots from their own handler, as FreeBSD's. Then the earliest left is armed, or the hardware stopped.
- **The HPET first,** as Linux: comparator 0 one-shot, 32-bit, legacy replacement route to ISA IRQ 0 through the IOAPIC's ISA table (an override usually makes it GSI 2). Armed as Linux's: delta clamped to 192 ... 0x7FFFFFFF cycles, comparator written, counter re-read; under 128 cycles left counts as passed, and the arming retried at the least delta, as Linux's three retries [inf: with interrupts off for a few µs, a fourth miss means SMIs; then the event runs at the next interrupt's re-check, logged].
- **The PIT without an HPET:** mode 4, 0xF to 0x7FFF counts; a longer wait fires early and is set again, so an idle machine wakes every 27 ms: a limit of that hardware. Recent Intel firmware can gate the PIT's clock off [unverified]; with neither, the panic stays.
- **One core:** the same code, with no one to send IPIs to: Linux's "No broadcast on UP" falls out.
- **Cost:** nothing at idle (nothing armed); one lock a deadline change; a walk over the cores a broadcast interrupt; an IPI a due core. Grows with the cores, as Linux's and FreeBSD's; only on machines whose APIC timer failed.
- **Not planned** (the user's choice, Dec 4, 2026): a comparator a core by FSB when the HPET has one per core (Linux's hpet_msi, FreeBSD's per_cpu), with no IPI hop. Linux uses it only without ARAT (`hpet_select_clockevents`), and the machines we aim at have ARAT, so it would only speed up a fallback they never take. Built if a machine without ARAT needs it, with deep C-states, which reuse this broadcast. How it would go: FSB-capable comparators from 2 up (0 shared, 1 the RTC's while the legacy route is on), one a core in order and the rest on comparator 0, as Linux (FreeBSD: all or none); the MSI to the core's own 0xec; cores with APIC IDs above 255 shared, as they need interrupt remapping; QEMU tests it with `-global hpet.msi=on -global hpet.timers=8`.
- **Tests:** unit, on fake hardware: the slots, the earliest armed, due cores run or sent IPIs, re-arming, the HPET arming check with a counter that runs past, the PIT's counts. Boot: `noapictimer` with 1 and 4 cores on the HPET; the PIT with QEMU's HPET off (`-machine hpet=off`).
