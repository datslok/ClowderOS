# The clock and the timers: the invariant TSC, the TSC deadline, the APIC timer

How the kernel tells the time (the TSC, a counter in every core, calibrated once) and how a core asks to be woken at a moment (the TSC-deadline timer, else the local APIC's own timer, one-shot), so idle cores take no ticks at all. From Linux, FreeBSD, Managarm, Haiku, Asterinas and QEMU's models. Written Dec 2, 2026, before the code. The APIC itself: `APIC.md`.

Tags: **[read]** is stated in a source, **[inf]** is our inference, **[unverified]** was recalled, second-hand or from a search snippet.

## Sources

- Linux (torvalds/linux master, Dec 2026): `arch/x86/kernel/tsc.c`, `tsc_msr.c`, `tsc_sync.c`, `apic/apic.c`, `cpu/amd.c`, `cpu/intel.c`, `cpu/vmware.c`, `cpu/common.c`, `process.c`; `arch/x86/include/asm/processor.h`, `clock_inlined.h`, `cpufeatures.h`; `kernel/time/clocksource.c`, `clockevents.c`, `tick-sched.c`; `Documentation/timers/no_hz.rst`; commit 604dc9170f24 (May 2019). Gleixner's hrtimer series (LKML, Feb 24 2026, merged for 7.1).
- FreeBSD (main): `sys/x86/x86/tsc.c`, `local_apic.c`; `sys/kern/subr_clockcalib.c`, `kern_clocksource.c`.
- Managarm (master): `kernel/thor/arch/x86/pic.cpp`, `hpet.cpp`. Haiku (master): `src/system/kernel/arch/x86/arch_timer.cpp`, `timers/x86_apic.cpp`. Asterinas (main): `ostd/src/arch/x86/kernel/tsc.rs`, `kvm_clock.rs`, `timer/apic.rs`, `cpu/cpuid.rs`.
- QEMU (master, 11.1.92): `target/i386/cpu.c`, `tcg/misc_helper.c`, `tcg/system/misc_helper.c`; `hw/intc/apic.c`, `apic_common.c`; `hw/acpi/core.c`; `system/cpu-timers.c`, `cpus.c`; `util/qemu-timer.c`.
- Intel SDM vol. 3A, the TSC-deadline section (10.5.4.1 in that edition, via a mirror) [read]. CPUID dumps from InstLatx64: a Kaby Lake 06-8E-09, eight Raphael (Zen 4), fourteen Zen 5 [read]. Intel's microcode release notes [read]. CachyOS's `linux-cachyos/PKGBUILD` [read].

## The TSC

- **Invariant:** CPUID 0x80000007 EDX bit 8: ticks at one rate whatever the core's speed or sleep state; Linux sets both CONSTANT_TSC and NONSTOP_TSC from it, on Intel and AMD alike [read].
- **Read ordered:** `lfence; rdtsc`, as Linux's `rdtsc_ordered`; Linux makes LFENCE dispatch-serializing on AMD for this [read].
- **AMD's check:** HWCR (MSR 0xc0010015) bit 24, TscFreqSel, must be set, or Linux warns "TSC doesn't count with P0 frequency!" [read].

### Where the frequency comes from

| | Order |
|---|---|
| Linux | CPUID 0x15 (Intel only), else CPUID 0x16 or the Atom MSRs, else the PIT (≤ 50 ms); then refined after ~1 s against the HPET or PM timer |
| FreeBSD | Hypervisor leaf 0x40000010, then 0x15 (only if ECX ≠ 0), else 0x16, else 100 ms against the PIT; then a regression against the HPET or ACPI timer to 1 ppm, at most 1 s |
| Managarm | kvmclock, else 100 ms against the HPET |
| Haiku | CPUID 0x15/0x16, AMD's P-state MSR, hypervisor leaves, else three PIT windows (6.7, 13.5, 27.3 ms) agreeing within 1 % |
| Asterinas | kvmclock, then 0x15 only if ECX ≠ 0 (refusing 0x16's estimate, citing Linux's 604dc917), else 100 PIT interrupts |

- **CPUID 0x15:** TSC = crystal × EBX / EAX, the crystal's Hz in ECX. Exact only when ECX ≠ 0; Linux sets "known frequency" (no refinement) only then [read].
- **Skylake and Kaby Lake report ECX = 0.** Linux's old table (24 MHz) is gone since 604dc917: the crystal is computed from 0x16's base MHz, "e.g. 23913043Hz instead of 24MHz" (3600 ppm off), so refinement runs [read]. A Kaby Lake dump: 0x15 EAX 2, EBX 226, ECX 0; 0x16 2700 MHz [read]; the laptop's own values are to be read on it.
- **AMD:** Linux never asks CPUID [read]. Haiku's P0 formula, 200 MHz × FID / DID from MSR 0xc0010064, is nominal [read]: a plausibility check, not the answer [inf].
- **Hypervisors:** CPUID 0x40000010 (EAX TSC kHz, EBX APIC bus kHz), exact; VMware also forces TSC_RELIABLE and KNOWN_FREQ in Linux [read].

### Calibrating against the PM timer [read, Linux]

- The PM timer runs at 3 579 545 Hz, 24 bits or 32 (FADT flag TMR_VAL_EXT); 24 bits wrap every 4.69 s.
- **A reference read** is bracketed by two TSC reads, kept only when the bracket is under 1/32 ms (31.25 µs), up to 5 tries: an SMI or emulation stall inside it is thrown away.
- **At boot** ~10 ms windows (50 ms in VMs), three tries, the lowest kept; with a PIT both must agree within 10 %.
- **Refined** ~1 s later, accepted only within 1 % of the first value, applied by Linux as "Refined TSC clocksource calibration: %lu.%03lu MHz".
- **Precision** [inf]: one PM tick is 279 ns; with a ~1 µs bracket, 50 ms gives ~20 ppm, 1 s ~1 ppm. The PM timer is itself a crystal of tens of ppm [unverified]: only an outside time source (the RTC over hours, NTP) fixes the absolute rate.

### Across cores [read, Linux]

- **IA32_TSC_ADJUST** (MSR 0x3b, CPUID 7 EBX bit 1): the boot core's is forced to 0 ("TSC ADJUST: CPU%u: %lld force to 0"), the others get their package's value, and the warp test is skipped; checked again at most once a second on idle entry, and every 600 s.
- **The warp test** without it: two cores take turns reading the TSC under one lock, any backward step is a warp; 20 ms for a package's first core, 2 ms for the rest.
- **The watchdog** (every 0.5 s against the HPET or PM timer) is dropped when the TSC is invariant, has TSC_ADJUST and there are at most 4 packages. `tsc=reliable` drops it too.
- FreeBSD treats AMD family ≥ 17h as synchronized everywhere ("the TSC uses a common reference for all sockets, cores and threads") [read].

### Turning cycles into nanoseconds

- **Linux's timekeeping:** mult and shift for at most 600 s of delta (shift 24 at ≥ 4 GHz, "~0.06ppm"), as its multiplier is 32 bits and NTP slews it [read].
- **Linux's sched_clock (`cyc2ns`):** `offset + (tsc × mul) >> shift` with a 96-bit product, two copies behind a sequence latch, the offset recomputed so time stays continuous when the rate changes [read].

## The timers

### The TSC deadline [read, SDM]

- CPUID.1:ECX bit 24; LVT timer mode bits 18:17 = 10b; MSR `IA32_TSC_DEADLINE` (0x6e0).
- "An interrupt is generated when the logical processor's time-stamp counter equals or exceeds the target value", then it "disarms itself and clears the IA32_TSC_DEADLINE MSR"; writing 0 disarms. So a deadline already past fires at once [inf].
- Changing it "may result in the delivery of a spurious timer interrupt": the handler checks the time.
- In xAPIC mode, an `mfence` between the LVT write and the WRMSR; in x2APIC "no fencing is required".
- **Linux:** "lapic-deadline", TSC/8, minimum 0xf ticks; no fence on the deadline write ("purely CPU local"). Since 7.1 the absolute expiry goes to the MSR in TSC cycles, no reading of the clock first [read]. Shut down by masking the LVT and writing 0 ("AMD erratum 411 and some Intel CPU behavior circa 2024").
- **Errata:** Linux refuses the deadline below a microcode revision per model: **0x52 for Kaby Lake** (06-8E, 06-9E), 0xb2 for Skylake, and others; "TSC_DEADLINE disabled due to Errata; please update microcode to version: 0x%x (or later)"; skipped under a hypervisor [read]. Intel's current Kaby Lake U microcode is 0xf6 [read].
- **FreeBSD** uses it only with an invariant TSC of known frequency (`hw.apic.timer_tsc_deadline`), and rewrites the LVT only when it changed [read]. **Managarm:** `setTimerDeadline(optional<u64> ns)`, absolute [read]. **Asterinas** uses it to fake a 1000 Hz tick [read].

### The APIC timer, one-shot

- **Registers:** LVT timer, initial count (TMICT), current count, divide (TDCR); a TMICT write starts it, 0 stops it, a 32-bit count [read].
- **Linux:** divide by 16, 0xf to 0x7fffffff ticks; calibrated over 100 ms and checked against the PM timer within 1 % ("APIC calibration not consistent with PM-Timer"); skipped on Intel when CPUID 0x15 gives the crystal, which also drives the APIC timer [read].
- **Managarm** clamps to 32 bits: "A clamped timer fires early but handleTimerInterrupt() reprograms it since its deadline is not reached yet." **Haiku:** divide by 1. **FreeBSD:** the smallest divider keeping a second under 2^32 [read].
- **ARAT** (CPUID 6 EAX bit 2): the APIC timer keeps running in deep C-states; without it Linux keeps the HPET or PIT as a broadcast timer around deep idle [read]. AMD's C1E bug (erratum 400) is K8 and family 10h only [read].

### Which timer each machine gets

| | TSC deadline | ARAT | Invariant bit | Timer |
|---|---|---|---|---|
| QEMU TCG, `qemu64` | No: "missing" in `TCG_EXT_FEATURES`; a WRMSR to 0x6e0 is silently ignored [read] | No | No (`TCG_APM_FEATURES 0`, even `-cpu max`) [read] | APIC one-shot, 1 GHz / divider [read] |
| Kaby Lake i3-7100U | Yes (microcode ≥ 0x52) | Yes | Yes | TSC deadline |
| Zen 4 7800X3D | **No**: bit 24 clear in all 8 Raphael and 14 Zen 5 dumps [read; the 7800X3D itself unverified] | Yes | Yes | APIC one-shot |

- **QEMU's TSC** is the host's RDTSC plus an offset, so it ticks at the host's rate however slowly TCG runs [read]. Its PM timer follows Windows' QueryPerformanceCounter, 24 bits [read]: calibration works, with jitter from emulation and Windows' scheduling [inf].
- **Zen's APIC timer** is said to run at 100 MHz [unverified]: to be measured.

### Ticks [read]

- **Linux's idle:** `tick_nohz_idle_stop_tick` programs the next timer event, or none at all (KTIME_MAX), and skips the write when it did not change. "Easily 2-3 times" the battery drain with a periodic tick; "A mainframe running 1,500 OS instances might find that half of its CPU time was consumed by unnecessary scheduling-clock interrupts" (`no_hz.rst`).
- **Gleixner's series:** hackbench reprogrammed the timer ~2500 times a second, cut to ~100; in a VM each is an exit.
- **FreeBSD:** one-shot and no idle ticks by default (`kern.eventtimer.periodic=0`, `idletick=0`), reloading only when the next event changed.
- **CachyOS:** HZ=1000 with NO_HZ_FULL: high resolution while busy, no tick when idle or running one task.
- No measured cost of one timer interrupt was found [unverified: ~1-3 µs on hardware].

## The plan

What ClowderOS takes, and what its cost grows with.

- **The invariant TSC is the clock; required.** Every CPU we aim at has it (Intel since Nehalem, AMD since well before Zen) [unverified dates]. Without the bit the kernel panics with what it needs, unless `tsc=reliable` (Linux's name) says to trust it: QEMU's software CPU never sets the bit, so the runner passes it.
- **Its frequency, exact sources first:** hypervisor leaf 0x40000010, then CPUID 0x15 with ECX ≠ 0; otherwise calibrated against the PM timer (the HPET when its table is read, a later line), with Linux's bracket rule: ~50 ms at boot, refined after ~1 s by the timer itself, accepted within 1 %. CPUID 0x16 and AMD's P0 only as plausibility checks, logged.
- **The conversion:** `ns = base_ns + ((u128)(tsc − base_tsc) × mult) >> 32`, `mult = 2^32 × 10^9 / Hz` from a 128-bit division once. One `mul`, no overflow for 2^64 ns (584 years), so no periodic rebasing and no tick to keep it [inf]. The three values behind a sequence counter, rewritten with continuity when the rate is refined.
- **The clock interface:** the kernel reads time only through it (rule 8); the math is pure functions, so tests feed a fake TSC and a fake PM timer (wraps at 2^24, stalls, rejected brackets). The log's `clock_ns` gets it, so lines show the time since boot.
- **One timer a core, absolute:** `timerArm(deadlineNs)`, `timerDisarm()`, one expiry callback that checks the time and re-arms when early. Two backends chosen once and logged as Linux: the TSC deadline when the CPU has it, the TSC is invariant, its rate is known and the microcode passes Linux's errata list (or a hypervisor); else the APIC timer one-shot, divide by 1, calibrated against the TSC (or CPUID 0x15's crystal), long waits clamped and re-armed. A fake backend for tests. The hardware is written only when the earliest deadline changes.
- **Idle:** arm the next event, `sti; hlt`; nothing armed when nothing is due. No periodic tick anywhere.
- **Left to later lines:** TSC_ADJUST and the warp test with the other cores; deep C-states without ARAT (`qemu64`) need a broadcast timer, but only `hlt` (C1) is used until then.
- **Cost:** at idle nothing; reading the time is `lfence; rdtsc`, a multiply and two loads; a timer interrupt only when something is due. Boot: ~50 ms of calibration on the boot core.
