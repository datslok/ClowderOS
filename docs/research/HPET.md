# The HPET as a second clock

When the TSC cannot be the clock (not invariant, or turned down by a setting), the kernel needs another counter to tell the time: the HPET, a chipset counter of at least 10 MHz read through memory, else the ACPI PM timer. From the HPET specification, Linux, FreeBSD, Managarm, Haiku, Asterinas and QEMU. Written Dec 3, 2026, before the code. The TSC and the timers: `TIME.md`.

Tags: **[read]** is stated in a source, **[inf]** is our inference, **[unverified]** was recalled, second-hand or from a search snippet.

## Sources

- IA-PC HPET specification 1.0a (Intel, Oct 2004), via a university mirror (Intel's link failed): 2.3 (registers), 2.4 (the counter), 3.2.4 (the ACPI table).
- Linux (torvalds/linux master, Dec 2026): `arch/x86/kernel/hpet.c`, `include/asm/hpet.h`, `kernel/acpi/boot.c` (`acpi_parse_hpet`), `kernel/tsc.c`, `tsc_sync.c`, `kernel/early-quirks.c`, `quirks.c`; `kernel/time/clocksource.c`; `drivers/clocksource/acpi_pm.c`; `drivers/char/hpet.c`; `include/acpi/actbl1.h`; `kernel-parameters.txt`. Commits 1ed95e52d902 (Apr 2016), 6e3cd95234dc (Oct 2021), b50db7095fe0 (Dec 2021), 233756a640be (2023).
- FreeBSD (main): `sys/dev/acpica/acpi_hpet.c`, `sys/x86/x86/tsc.c`. Managarm (master): `kernel/thor/arch/x86/hpet.cpp`, `pic.cpp`. Haiku (master): `timers/x86_hpet.cpp`. Asterinas (main): `ostd/src/arch/x86/timer/hpet.rs`, `mod.rs`.
- QEMU (master): `hw/timer/hpet.c`, `include/hw/timer/hpet.h`, `hw/i386/pc.c`, `acpi-build.c`.
- Read costs: Lutomirski's commit message (lkml.iu.edu 1604.1/03991), FreeBSD's freebsd-performance list (Apr 2009), Red Hat's RHEL-RT 7 tuning guide (a search snippet only).

## The hardware [read, spec]

- **Registers,** a 1 KiB block: 0x000 capabilities and ID, 0x010 configuration, 0x020 interrupt status, 0x0f0 the main counter; timer N's at 0x100 + 0x20·N (configuration), +0x08 (comparator), +0x10 (FSB route).
- **Capabilities:** bits 63:32 the period in femtoseconds (non-zero, at most 10^8 fs: 100 ns, so at least 10 MHz); 31:16 vendor; bit 15 legacy routing; **bit 13 a 64-bit counter**; 12:8 timers less one; 7:0 revision.
- **Configuration:** bit 0 counts (ENABLE_CNF), bit 1 legacy routing (LEG_RT_CNF).
- **The counter:** read as 32 bits at 0x0f0 or 0x0f4, or as 64 bits at 0x0f0 in one access; written only while halted; a 32-bit counter reads 0 above. Reads are monotonic. Two 32-bit halves of a 64-bit counter can tear (2.4.7); one 64-bit read cannot.
- **Accuracy:** ±500 ppm over 1 ms or more, ±2000 ppm under 100 µs.
- **The ACPI table** ("HPET", revision 1): byte 36 the block's ID (the capabilities' low 32 bits), 40 the base (a Generic Address Structure), 52 the HPET's number, 53 the minimum tick (16 bits), 55 page protection (0 none, 1 4 KiB, 2 64 KiB). Linux's `acpi_table_hpet` has the same layout.
- **Typical rates** [unverified]: 14.31818 MHz on older chipsets and AMD's, 24 MHz on Intel's since Skylake; QEMU's 100 MHz [read]. A 32-bit counter wraps in 300 s, 179 s, 42.9 s.

## Linux

- **Found** (`acpi_parse_hpet`): an address space other than memory refused (`HPET timers must be located in memory.`), base 0 refused (`HPET id: %#x base: %#lx is invalid`), the known bogus 0xfed0000000000000 mended only with `hpet=force`; `ACPI: HPET id: %#x base: %#lx`; 1 KiB reserved as `HPET <n>`.
- **Checked** (`hpet_enable`, prefix `hpet: `):
  - Intel with PC10 (CPUID 5 EDX 31:28 non-zero and `MSR_PKG_CST_CONFIG_CONTROL` & 0xf ≥ 8): `HPET dysfunctional in PC10. Force disabled.`, as the HPET stops there (Coffee Lake on). Baytrail likewise by an early quirk.
  - The configuration register polled up to 1000 times for something other than all ones (AMD SB700's SMM emulation): `Config register invalid. Disabling HPET`.
  - The period within 100,000 fs (0.1 ns) and 100,000,000 fs (100 ns).
  - Counting and legacy routing off, each timer's enable, level and FSB bits cleared; leftovers logged `Global config: Unknown bits %#x`, `Channel #%u config: Unknown bits %#x`.
  - Restarted, then given 200,000 TSC cycles to move: `Counter not counting. HPET disabled`.
- **As a clocksource:** `hpet`, rating 250 (TSC 300, `acpi_pm` 200, 120 with PIIX4's triple read). **Reads only the low 32 bits** (`CLOCKSOURCE_MASK(32)`), relying on timekeeping's updates within the wrap. On SMP one core reads while the others wait for its value: reads at once from hundreds of cores serialise on the MMIO and caused soft lockups.
- **Switching:** a failed warp test or the watchdog marks the TSC unstable (`tsc: Marking TSC unstable due to check_tsc_sync_source failed`), and the best other source takes over: `clocksource: Switched to clocksource hpet`. The watchdog (0.5 s, against the HPET) is off since 2021 for CPUs with constant, nonstop TSC and TSC_ADJUST on at most 4 packages (2 until 2023).
- **Calibrating the TSC:** the HPET first, else the PM timer (`pit_hpet_ptimer_calibrate_cpu`, `tsc_refine_calibration_work`).
- **User space:** the vDSO's HPET read was removed in 4.7 (2016): mapping a buggy device's page to users was unsafe, and its reads were so slow the system call hardly mattered. With the HPET as the clock, `clock_gettime` is a system call.
- **Settings:** `hpet=disable|force|verbose`, `nohpet`, `clocksource=<name>`, `tsc=unstable|reliable|...`.
- **Quirks:** undocumented HPETs force-enabled on ICH6-9, VIA, ATI IXP400, NVIDIA MCP, Intel E6xx (`quirks.c`), only relevant to machines too old for our CPUs' features [inf].

## Read costs

| Counter | One read | Source |
|---|---|---|
| TSC | ~20 ns (60 ns with `clock_gettime`) | Red Hat [unverified] |
| HPET | "thousands of cycles", "several µs" on some; ~0.6-1.2 µs a `clock_gettime` | Linux's comments, Lutomirski [read]; FreeBSD list, Core 2 [read]; Red Hat [unverified] |
| ACPI PM timer | ~1.2-2.4 µs (port I/O) | FreeBSD list [read]; Red Hat [unverified] |

## Other kernels [read]

| Kernel | The HPET |
|---|---|
| FreeBSD | A timecounter of quality 950, 32-bit; TSC 1000 when synchronised and invariant, 800 otherwise, so the HPET wins over a lesser TSC. `HPET never increments, disabling`; AMD's extra timer mended (vendor 0x4353). A vDSO path through `/dev/hpet`. |
| Managarm | Through uACPI's table, memory space asserted; used to calibrate the APIC and TSC, and as the clock without an invariant TSC (`getClockNanos`), as planned here; overflow a TODO. |
| Haiku | A timer source only, priority 0 ("Fix HPET in SMP mode"), so never chosen. |
| Asterinas | A driver never called; the APIC only. |

## QEMU [read]

- `pc` and `q35` have one by default; `-machine q35,hpet=off` takes it away.
- At 0xfed00000, 3 timers, a 64-bit counter at 100 MHz (period 10,000,000 fs); capabilities 0x8086a201 with the period above; ACPI table block ID 0x8086a201, number 0, minimum tick 0, protection 0.
- QEMU's software CPU never sets the invariant-TSC bit (`TIME.md`), so without `tsc=reliable` a boot test lands on the HPET clock, and with `hpet=off` too on the PM timer.

## The plan

- **When:** the TSC is the clock when invariant (or `tsc=reliable`); otherwise, or with `tsc=unstable` or `clocksource=hpet`, the HPET; without a working HPET (or with `hpet=disable`, `clocksource=acpi_pm`), the PM timer. Today's panic stays only for a machine with none. Chosen once at boot, as there is no watchdog: an invariant TSC is required to be the clock and a warped core is parked (`SMP.md`), so the TSC never fails later [inf].
- **One counter interface:** a name, a read function, a mask and a rate, for the TSC, the HPET and the PM timer alike. The clock's arithmetic (`clock.c`) is unchanged: it counts the chosen counter's ticks. The calibration's reference (today the PM timer only) uses the same interface, HPET first as Linux.
- **The HPET read as 64 bits** when it has them, one MMIO load: no wrap in 5,800 years at 100 MHz, so no wake-ups. Linux reads 32 bits as it has a tick anyway; we have none (a comment says why).
- **Narrower counters extended:** a 32-bit HPET or the PM timer (24 or 32 bits) is extended to 64 bits from the last value seen, which any reader moves forward a quarter wrap at a time; a timer event each half wrap keeps it fresh when idle. Cost only on such machines: one wake-up per 150 s (32-bit at 14.3 MHz), per 10 minutes (a 32-bit PM timer), per 2.3 s (a 24-bit one).
- **The PM timer checked** as Linux's `init_acpi_pm_clocksource` before it is clock or yardstick (Linux's 100 µs waits between rounds left out: nothing times them before the clock).
- **Timers:** on the HPET or PM clock the TSC deadline is not used (its cycles no longer map to the clock); the APIC timer one-shot, its rate measured against the clock's counter.
- **Linux's checks and lines** as above, PC10 included, and the table checked at the boundary (memory space, a non-zero page-aligned base, the period bounds).
- **Left out until measured:** Linux's shared read among cores (for hundreds of cores); mapping the HPET to user space (Linux removed it).
- **Cost:** on the TSC, nothing changes. On the HPET, each `clockNow` is an uncached read of about a microsecond.
