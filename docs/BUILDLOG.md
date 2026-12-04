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
| [docs/buildlog/phase-3-part-3.md](buildlog/phase-3-part-3.md) | Phase 3's cores to the page caches: the locks, per-core data, the cores started, the topology, the vectors, the TSC across cores |
| This file | Phase 3 from the corrected errors' interrupts on: the HPET clock, the kernel's own trampoline, the MTRRs, the boot tests at once, NMIs across cores |

---

## Phase 3: Interrupts, time, cores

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
- Stage 1, the stop: before it, two cores panicking at once shared one depth count, so the second's panic printed as a panic in the panic. The first core now owns it (Linux's `panic_cpu`), and stops the others before writing a line: Linux's lines wait in a lockless ring until the stop, ours print as written, so the order moved, not the lines. `Shutting down cpus with NMI` is written after the call trace, where Linux's ring has it. The test needed a core deaf to the stop vector: a one-shot timer event on CPU 1 that never returns. The NMI took it after the full second, as Linux's; the three halted cores stop at once.
- 16 unit tests, 10 planted bugs caught (two plants first failed to build, one test could not tell a bit past the map's end from the end itself); 4 kernel plants caught by the three boot tests.
- Stage 2, the backtraces, with two fixes to the plan (the user's go, Dec 3): a stuck core never copies its own deferred lines, so the asking core copies them, after waiting for the writer's marked batch to end; and in a panic the other cores' lines come after the call trace, Linux's order, though taken before the stop. Linux's `printk_trigger_flush` only nudges other cores; ours copies, as a core with interrupts off never runs its irq work.
- `boot-backtrace-test` found a race older than this stage: cores readying their deferred logs at once pushed onto the list without a lock, and CPU 1's was lost, so its trace never printed. Now one compare-exchange. The suite then lost its last line once: an idle core was still printing its own backtrace when the boot core ended QEMU. A pass now syncs the log first (`logSync`, Linux's `pr_flush`); 8 runs in a row passed.
- The panic's walk took the boot core's stack top on every core, so a panic elsewhere walked nothing; now the stack of the core's own holding the frame (`exceptionsStackTop`), which the backtrace's walk uses too.
- Linux's `panic_print` is deprecated for `panic_sys_info` (read Dec 3: `sys_info_parse_param` replaces, skips unknown names, stops at the first empty one); both taken. The runner learned `--expect-in-order` and `--expect-before`, as the order is the point of these tests and idle cores answer in any order.
- 26 unit tests and 2 runner tests new; 25 unit, 5 kernel and 3 runner plants caught, five after a rewrite or a stronger test (`docs/architecture/stop.md`). A backtrace NMI takes 1 to 1.6 ms in QEMU, so Linux's `took too long` line follows each.
- Stage 3, Intel's broadcast #MC: `mce/core.c` read again in full by GitHub's API (the raw site refused, 429), and QEMU's `mce -b`. Each wait a small step function under one loop, so a script plays the other cores at each pause, deterministic; Linux's spin count became the kernel's clock. Linux's single `mce_panicked` turned out to matter: the Monarch panics, the others wait with interrupts on, and in QEMU the stop vector took them, no NMI needed. The first build returned 0 for both "go on" and "panic" from the meeting's end; the first unit run caught it.
- 14 unit tests (12 scripted, 2 racing four threads, 100 runs without a failure) and 2 boot tests; 16 planted bugs caught. Not reached by a test: a fatal error only the second scan finds (Linux's "might have found something new"), which QEMU's injection cannot make. The kernel glue left the Windows tests' build, as `smp/`'s glue did.

### `slab-own-drain`: each core empties its own slab magazines (Dec 3, 2026)

- Research first (`docs/research/MEMORY.md`, "Draining across cores"): illumos locks each core's magazines, Haiku takes a read-write lock on every request, FreeBSD binds its drain thread to each core in turn. The user chose Linux's call-function interrupt (0xfc), so the fast path keeps no lock.
- Stage 1, `smp/call.c`: one request a core and an inbox of senders a core, a send only when the inbox word was empty, a wait that ends when each target answers or goes offline; refused with interrupts off, where two cores calling each other would wait for ever. 6 unit tests, 8 threads calling each other 2,000 times each; 9 plants caught, two as hangs.
- Stage 2: `slabDrain` empties its own core's magazines, asks the others, then the stores and the empty slabs. The threaded slab test now runs in 2 MiB, so 8 cores run out about 19,000 times a run, answering each other while they churn. 4 unit tests new, 8 plants caught.
- Stage 3: a boot check, every core filling its magazines by the call and emptying them when the boot core drains. Its first boot panicked by design: the boot core runs with interrupts off until it idles, so the call was refused; the check now turns them on for its span. 6 kernel plants caught by `boot-smp-test`, the first two only after rewrites that built.

### `mistakes-log`: mistakes counted, three of Caracal's hooks (Dec 4, 2026)

- The user asked to see how Caracal handles mistakes: a log in which each one is counted, and at 3 a rule, skill or hook against it (the user's rule there, Dec 3). Taken here as `docs/MISTAKES.md`, its rule in `.claude/rules/working.md` since the root `CLAUDE.md` sat 3 bytes under its 8 KB budget. Mistakes already known here, from the tooling rule and Claude's notes, start at 1, "earlier".
- Three of Caracal's hook checks ported with their tests, all earned there by repeats: a heredoc with a backslash blocked (14 times in Caracal), a branch made earlier in the same command counted for its commit through `&&` (3), a code commit on a feature branch without `ROADMAP.md` blocked (2).
- 12 tests new; 5 planted bugs caught. Not tested: the roadmap check's wiring into the commands check end to end, which needs a repository with changes.

### `tlb-shootdowns`: a TLB flush on every core (Dec 4, 2026)

- Research first (`docs/research/TLB.md`): Linux's `flush_tlb_kernel_range` flushes kernel ranges on every online core, lazy ones too. AMD's manual (vol. 3) could not be had, so INVLPGB's encoding comes from Linux's `tlb.h` and FreeBSD's quote of the manual. FreeBSD's April 2026 fix: its 2 MiB-step INVLPGB skipped small pages and corrupted memory on Zen 4 and 5, so ours steps 4 KiB only.
- Linux's kernel-range INVLPGB passes no "address valid" bit, which by Linux's own comment matches every address. FreeBSD's passes it, and so does ours: the narrow match.
- The plan changed twice while reading the code. A core coming online now flushes its whole TLB after setting its online bit, since a flush asks only online cores. And stage 3 shrank: a free will only queue once stage 2 is in, so no deferred work is needed.
- Stage 1: 13 unit tests (one core, three other cores played in turn, INVLPGB pieces, the Zen 2 and Zen 5 rules); 12 plants caught, one only after a rewrite that built. The boot check, every core reading a remapped page, panicked with "the TLB kept a page's old entry on 3 cores" for both kernel plants, so QEMU's TCG keeps stale entries per core as hardware does.
- Stage 2: freed vmalloc and device ranges wait, pages and addresses both, for one flush over all of them, as Linux's lazy purge; Linux frees the pages at once. A purge runs past Linux's cap (`fls(cores) × 32 MiB`), when addresses run out, and as the buddy's reclaimer. A purge from the buddy could have met the area's lock held around its own record allocation, so records are now had before the lock, as Linux's preload; a test fake refuses any allocation under it.
- The record went from 64 to 72 bytes with the list link, into kmalloc's 96-byte class; the link now shares `largestBelow`'s place, unused in the busy tree, back to 64 (checked by a `static_assert`). The doc's "40 bytes" had been stale since the owner field.
- 8 area tests and 1 vmalloc test new, the vmalloc model test counting waiting pages; 13 unit plants and 1 boot plant caught. Two lines in `release` reset fields `carve` always overwrites, so no plant could catch them; removed.
- Stage 3 needed no new code, only proof: a free with interrupts off already only queues, and a purge past the cap there either cannot flush and waits, or gives back through the slab and the buddy, whose locks shut interrupts out. A unit test (the fake has no `unreached` to call, so a free that tried to flush would crash it) and a boot check, each other core freeing a buffer in its call-function handler; 2 unit and 2 kernel plants caught.
- clang-format split two new log lines' adjacent literals mid-word, one already committed in stage 2: the third time this mistake was logged (`docs/MISTAKES.md`), so a hook against it is proposed.

### `split-literal-hook`: the format hook catches split string literals (Dec 4, 2026)

- clang-format split adjacent string literals mid-word on lines past 120 columns three times (`docs/MISTAKES.md`), so by the mistakes rule a hook: the format check counts joins of literals before and after formatting, and more after exits 2, naming the file.
- The first test's input did not make clang-format split; the real log line from `tlb-shootdowns` did, so it is the test. 2 tests new, 3 plants caught.

### `kaslr`: the kernel and its regions at random places (Dec 4, 2026)

- Research first (`docs/research/KASLR.md`): Linux slides its image in 2 MiB steps within 1 GiB (9 bits) and moves the direct map, vmalloc and vmemmap in 1 GiB steps (about 15 bits each). Limine slides a position-independent kernel with `kaslr: yes`, from RDSEED or RDRAND, in 4 KiB steps. The user chose Limine's slide; the kernel moving itself would leave every pointer stored before the move stale.
- Stage 1: built position-independent, the kernel's code grew 0.35% (168,537 to 169,129 bytes); Limine fixes 338 stored addresses, 160 bytes of RELR. The first link put constant tables of addresses (`.data.rel.ro`) in writable data; the linker script now keeps them read-only.
- Booted slid, the kernel ran until the check of its link address refused it, and the call stack had no names: both now follow the slide, and a panic prints Linux's `Kernel Offset`, on the panic screen too, for photos of real machines. `%#llx` prints 0 as `0`, so the line spells `0x` as Linux's does.
- 5 unit tests new, 3 changed; 7 plants caught. Boot tests had expected kernel addresses to start `ffffffff8`; slid, the ninth digit is anything from 8 to f.
- Stage 2: the direct map, vmalloc and page array at random 1 GiB steps, Linux's walk in a pure function whose picks come through a callback, so tests force the lowest and highest. Linux's pool leaves out the steps between regions, so its last could end 2 GiB past the space; ours counts them, and a test ends exactly at the space's end.
- The bases are one `kernelLayout`, read-only after init; the fixed constants were renamed (`DIRECT_MAP_FIXED_START` and others), so no kernel code kept a fixed address unseen. The random generator now starts before memory. In QEMU: 93 TiB of room, about 31,000 places a region.
- `nokaslr` keeps the fixed places; the Makefile gives a test with it Limine's `kaslr: no` too. 8 unit tests new; 11 unit plants and 2 kernel plants caught, after one rewrite: a plant dropping only the room's division kept every rule, so the highest picks now check Linux's shares.

### `random-reseed`: one base generator, reseeded on Linux's schedule (Dec 4, 2026)

- Read from Linux master's `drivers/char/random.c`: `base_crng` with a generation, per-core crngs rekeyed by fast key erasure on their next use when the generation moved, `crng_reseed` from a delayed work every 60 s (`CRNG_RESEED_INTERVAL`), early half the uptime, at least 1 s, until 120 s. Ours follows it; each core no longer seeds itself from its own RDSEED at start, as Linux's do not.
- Linux's new key hashes its input pool with RDSEED words by BLAKE2s. With no pool until there are devices, ours is a block under the old key XORed with the fresh words: as hard to guess as the harder of the two. The pool is on the roadmap for phase 6.
- `random/` sits below `time/` in the layers, so the timer event lives in `init/main.c` and only calls `kernelRandomReseed`. The reseed runs in the boot core's timer interrupt, about 70 us of RDSEED on Zen 4 once a minute; a roadmap line moves it to a worker thread with phase 4.
- The boot's check reseeds, then has every core draw: a core's generation may be later than the check's (the timer may reseed meanwhile), never earlier. A plant dropping the reseed passed it at first, so the check also requires the generation to move.
- `NS_PER_SECOND` and `NS_PER_US` were defined in five files; now once, in `lib/time_units.h`.
- 7 unit tests new; 9 of 10 unit plants caught (the tenth, `>=` against `>` at 120 s, gives the same interval: Linux's boundary changes nothing), 3 kernel plants caught, one of them the timer's reseed firing at 1.26 s in `boot-test`'s idle.

### `serial-commands`: commands typed into the running kernel over COM1 (Dec 4, 2026)

- Linux has no command shell in its kernel; the nearest is magic SysRq on a serial line, run from the port's receive path. Ours runs each line from COM1's interrupt the same way, a table of commands in `init/`, the line building and lookup pure in `lib/` for the unit tests. Off unless `serial_commands`: on a real machine the port is a way in.
- Read from Linux master: the 16550A's receive FIFO triggers at 8 bytes (`UART_FCR_R_TRIG_10`), not the 14 the port had used; the receive path reads at most 256 bytes an interrupt. One more of Linux's: a read of the line status clears its error bits, and our transmit poll reads it, so the poll keeps them for the byte (`lsr_saved_flags`).
- COM1's ISA line is edge-triggered: past the 256-byte bound the interrupt is turned off and on so the chip raises its line anew, or a line left high would never interrupt again.
- The runner puts the serial port on a socket with `logfile=`, so QEMU still writes the log the checks read; a thread drains the socket so it never fills. `boot-commands-test` passed on its first run, each command sent once the reply before it was logged.
- `memory` runs while other cores allocate, so the counts are read under the buddy's lock, as Linux's `/proc/buddyinfo`, through two new buddy calls.
- 18 kernel unit tests and 4 runner tests new; 13 unit plants and 5 kernel plants caught, after one rewrite: a plant dropping `isBlank`'s last use failed `-Werror`, the mistake the add-test skill's new line names.
