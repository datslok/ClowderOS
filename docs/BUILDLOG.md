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
| [docs/buildlog/phase-3-part-4.md](buildlog/phase-3-part-4.md) | Phase 3 from the corrected errors' interrupts to NMIs across cores: the HPET clock, the kernel's own trampoline, the MTRRs, the boot tests at once |
| This file | Phase 3 from the slab's own drain on: the TLB shootdowns, KASLR, the reseed, serial commands, the shared timer, the laptop on both timers; phase 4 from the threads on |

---

## Phase 3: Interrupts, time, cores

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

### `timer-broadcast`: one shared timer when no core's APIC timer can be used (Dec 4, 2026)

- Read from Linux, FreeBSD, Haiku, Managarm and Asterinas master (`docs/research/TIMER_BROADCAST.md`). Linux keeps the APIC timer as a dummy and runs every core on a periodic tick from the HPET or the PIT, idle or not, without high resolution; FreeBSD keeps one global HPET comparator armed for the earliest event of all CPUs and wakes the due ones by IPI. Ours is FreeBSD's, as the tick would wake idle cores; Haiku, Managarm and Asterinas have no fallback.
- The slots are pure (`time/broadcast.c`), the HPET's arming too: Linux's check (the counter read again after the comparator is written, under 128 cycles left counts as missed) with FreeBSD's doubling instead of Linux's raised minimum. A later deadline leaves the hardware, as Linux's: one early interrupt instead of a walk over the cores at each change.
- The first 4-core boot panicked on a corrupt slab, then on another run no other core's event fired: the slots were sized by `smpCoresKnown()`, which says 0 cores until the others start, after the timers. A log of the size found it; now `smpCores.possible`, and each APIC ID asked at the wake-up.
- Then the boot hung: COM1's check gave back CPU 1's 0x20 and erased CPU 0's, the HPET's, as device handlers sat in one table by vector though vectors are taken per core. Fixed as Linux's per-CPU `vector_irq`, a table a core for the device vectors (1.6 KiB a core); its own roadmap stage.
- A boot check new to every SMP boot: each other core's event 1 ms ahead fires (`boot: timer: an event 1 ms ahead fired on each of 3 other cores`).
- The 1 ms event on the HPET fires 0.5 to 2 ms late in QEMU, as on the APIC timer: emulation's cost.
- The PIT where there is no HPET with a legacy route, stopped as Linux's `clockevent_i8253_disable` (mode, a count of 0, mode again), as QEMU's PIT heeds the mode only at its next interrupt. So the slots no longer stop the hardware again when a stray interrupt finds it stopped: that would load the count and fire for ever. The runner's `--no-hpet` gives q35 without its HPET; `boot-noapictimer-pit-test` passed on its first run. 3 PIT unit tests; 8 PIT plants caught, after two rewrites (a parameter's and a function's last use dropped); mode 0 for mode 4 passes in QEMU, which fires once at a count's end either way, so only the unit test guards the mode byte.
- 9 broadcast, 8 HPET and 4 vector unit tests new; 9 + 5 unit plants caught (two vector plants missed at first: a table overrun and a fallback no one needed, now checked and dropped), 6 of 7 kernel plants caught; the legacy-route bit left off still passes in QEMU, which wires channel 0 the same either way, so only its unit test guards it.

### `laptop-boot-timers`: the test laptop booted on today's kernel, twice (Dec 4, 2026)

- The user asked for it, as the laptop "might be less forgiving than the VM". Both boots were clean to the end of the boot's checks, read from the user's photos; no code changed.
- Default boot: `smp: 3 cores woken through the trampoline in 1524 us`, the kernel's own trampoline's first run on hardware. `TSC deadline timer available` with no `[Firmware Bug]: TSC_DEADLINE disabled`, so the laptop's microcode passes Linux's Kaby Lake check; its 1 ms event fired 0 us after its time, and the cross-core check fired on each of the 3 other cores.
- Corrected errors by interrupt on hardware for the first time: `mce: CPU n: 8 banks, 6 by interrupt, 2 polled every 300 s` on all 4 CPUs (CMCI; QEMU has none).
- The TSC: 2399.992 MHz from the HPET in three 10 ms windows, refined to 2400.000 MHz a second later, the chip's rated 2.4 GHz.
- Second boot with `cmdline: noapictimer` added to the stick's `limine.conf`: `Disabling APIC timer`, then `every core's events on the HPET's comparator 0, IRQ 0 on CPU 0's vector 0x20; others woken by 0xec`. The HPET was accepted, so the PIT fallback was not needed.
- Its 1 ms event fired 6 us after its time (QEMU: 0.5 to 2 ms), and the cross-core check fired on each of the 3 other cores through the wake-up IPI.
- The laptop's HPET: 8 comparators, a 64-bit counter at 23.999999 MHz. Every path waiting on hardware has now run there but AMD's INVLPGB, which needs the dev PC.

### `drop-hpet-per-core`: no comparator a core (Dec 4, 2026)

- Read from Linux, FreeBSD and QEMU master: Linux gives cores their own HPET comparator by FSB only on CPUs without ARAT (`hpet_select_clockevents`). The test laptop and the dev PC both have ARAT and a working APIC timer, so it would only speed up a fallback they never take (6 us late on the laptop's shared timer).
- The user's choice: off the roadmap, the plan kept in `docs/research/TIMER_BROADCAST.md` for a machine without ARAT. Phase 3's work is done but the dev PC's boot, which waits for the user.

### `docs-review-phase-3`: phase 3 closed (Dec 4, 2026)

- Phase 3 closed with the `docs-review` skill: the heading `(done, Dec 1-4 2026)`, the milestone ticked (checked by the user on the laptop's photos), phase 4 current, the status line and README's status; the OS guide's chapter 3, from the first real boot to the shared timer.
- The docs check caught two code comments still placing ACPI's tables "in phase 3" (`init/memory.c`, `mm/io_map.h`); rewritten as the code is now.
- The test laptop's exact CPU model left a test comment and two research lines, as the laptop's specs are private; it stays in git's history.
- `docs/LAYOUT.md`'s rows for `irq/`, `time/` and `smp/` name what grew in them; `smp.md` lost two QEMU measurements already in the build log.
- Notes from Claude's memory that are rules moved to `.claude/rules/tooling.md` (`error:` in build output, the suite's QEMUs and the Stop hook, a merge untracking a file, Linux's source by `gh api`); the code style's unit example is one the code has (`timeout_ns`).
- The docs check's 89 report lines otherwise left as before: Linux's names quoted on purpose, the user's choices' dates, budgets and costs, not history.

## Phase 4: Processes and system calls

### `sched-threads`: kernel threads and the switch, the scheduler's first stage (Dec 4, 2026)

- Research first (`docs/research/SCHEDULER.md`), from Linux's master of Dec 2026, FreeBSD's ULE, Haiku, Managarm, Asterinas, scx_lavd, BORE and the EEVDF paper: Linux's EEVDF as it is since 7.3 (one flat queue a core), no periodic tick, full preemption. Six stages on the roadmap; real-time classes and MWAIT idle got lines of their own.
- The switch is Linux's `__switch_to_asm`: six registers, the stack pointer swapped. A new thread's frame returns into `archThreadStart`, rbx and r12 carrying its function and argument, its frame pointer 0, so a thread's call trace ends there (`boot-thread-panic-test`).
- The switch's assembly runs in the Windows tests too: declared `sysv_abi`, Clang calls it with the kernel's convention from Windows code, so a test thread on a heap stack switches back and forth with the test, and the thread tests run real threads through it.
- A thread's stack is `KERNEL_STACK_SIZE`, the constant every core's stack already had, not a second one of the same value; vmalloc's guard page lies below it. The exceptions' `TASK` slot is now the running thread's, updated at each switch, so an overflow in a thread is named as the boot stack's (`boot-thread-overflow-test`; KASLR puts it anywhere in `ffff...`, so the test rejects the boot stack's `ffffffff`).
- Each core's own context is adopted as its idle thread, `swapper/N`, its stack bounds read from that watch, so no new plumbing reaches the cores' starts.
- An exited thread is freed by the next one once off its stack; two freed stacks are kept a core and cleared on reuse, as Linux's: `boot-threads-test` sees 2 of 3 new stacks come from the cache.
- Turns go in the order threads became ready until EEVDF's stage; nothing preempts yet.
- Planted bugs: 16 caught by the unit tests (list links, the switch's return value and register order, the frame's alignment and frame pointer, turn order, the cache, the stack end, interrupts on in a new thread, names, the running report) and 4 by the boot tests (the stack watch twice, the assembly's ELF types, the cache).

### `sched-eevdf`: EEVDF's queue, pure, the scheduler's second stage (Dec 4, 2026)

- Linux master's fair class read again before building: since 7.3 `avg_vruntime` itself moves v0 to V each time V is read, so keys stay small with no separate step; followed function for function in `sched/fair.c`, Linux's features at their defaults.
- Weights unscaled (1024 at nice 0, Linux's internal 2^20 is for cgroup shares): the sums keep 10 bits more room, so Linux's `PARANOID_AVG` fallback and its moving v0 to a heavy joining thread are left out, each with the reason in a comment. Eligibility's product stays in 128 bits.
- Virtual time multiplies by Linux's 2^32 / weight in one 128-bit product instead of dividing; Linux's table rounds to nearest, so it is off by at most 1/48388 relative, as Linux's.
- 26 unit tests in `tests/fair_test.c`, among them the pick against a brute-force scan by the definition over random runs, the tree's values after every change, and the paper's lag bound held exactly (no slack) by eight mixed threads over a second of fake time, crossing v's wrap.
- The lag test first measured lag from the v's themselves, which is circular: a planted bug making v ignore weight passed. Now measured as the paper's, an ideal fluid share (time x w / W) less the run time had; it catches that bug.
- Planted bugs: 28, all caught. Four were missed at first and got tests: V's rounding with v0 past V, the running thread's term in eligibility (both needed v0 moved away from where it sits by chance), a delayed thread's two clamps, and the lag clamp's largest slice.
- Not wired to the cores yet; the turns stay round-robin until stage 3.

### `sched-core`: the scheduler on a core, the slice's timer and preemption, the scheduler's third stage (Dec 4, 2026)

- Linux master read again before building (`hrtick_start_fair`, `hrtick`, `__schedule`, `preempt_schedule_irq`, `irqentry_exit_cond_resched`, x86's `preempt.h`): the slice's timer is set for the running thread's virtual deadline, (deadline - v) x weight / 1024, at least 10 us, not moved by 5 us or less; its firing asks for a switch without checking further.
- Linux's x86-64 count is now 64 bits, its reschedule bit at 63 (`HAS_SEPARATE_PREEMPT_RESCHED_BITS`), NMIs 4 bits: followed. It is a core's word, never saved per thread, as every switch happens at count 2.
- Clang drops the segment from a `__seg_gs` operand in inline assembly (`decq (%rax)`, not `decq %gs:...`), so the count's five operations are written with `%%gs:` by hand in `arch/preempt_count.h`; the tests put a `thread_local` in its place.
- Unlike Linux, the timer is disarmed as soon as one thread is left, so a core with one thread takes no interrupt; and `schedule` restores each thread's interrupt flag instead of turning interrupts on, as the boot core's start runs as its idle thread with them off.
- On the real clock the boot's three yielding threads no longer go round-robin: a thread that ran past its share keeps its deadline when it yields (only one owed time forfeits, Linux's rule). The boot test now counts each thread's turns; the unit tests keep the order with the clock stopped.
- `test-preempt`: two threads never yielding took 9 turns each in 50 ms of 1.4 ms slices in QEMU, none while the other held a spinlock; a timer's handler meanwhile counted `in_interrupt`.
- `docs/architecture/boot-tests.md` was at its 20 KB budget: the rows of the clock, timers, cores, NMIs, stops and machine checks moved to `boot-tests-cores.md`.
- Planted bugs: 21 caught by the unit tests (the folded bit, the enable's switch, `inInterrupt`, the interrupt return's two checks, the spinlocks' count and order, the timer's arming, disarming, length and 5 us slack, the idle thread's preemption, the expiry, scheduling while atomic, a switch with interrupts off, a new thread's count, yield), one of them by hanging the tests (the reschedule bit never cleared); 3 by the boot test (no switch on the interrupt's return, no hard-interrupt count, no expiry). Two plants first failed to build, a name left unused.

### `make-output-hook`: make's output never cut short nor searched for `error` alone (Dec 4, 2026)

- Both mistakes reached 3 in `docs/MISTAKES.md` during `sched-core`; the user asked for the hook. In a pipeline starting with `make`, `head`, `grep -m` and `Select-Object -First` are blocked, and so is a search whose text holds `error` without its colon.
- The command reader now marks a command after a lone `|` as reading the one before, so only `make`'s own pipeline is judged: `make && grep -c Error build.log` and `git log | head` pass.
- Planted bugs: 10 of 11 caught; the one missed, stripping `-Werror` from the searched text, guarded nothing real and was removed instead.

### `heredoc-hook`: no heredoc feeds an interpreter or writes a file (Dec 5, 2026)

- Docs edited by Python through a heredoc reached 3 in `docs/MISTAKES.md` during `sched-wake`; the old hook blocked only a body holding a backslash, so these slipped through.
- The check reads the heredoc's own line: the program holding the `<<` and those reading it through pipes after. Blocked when one is Python, Perl, Node or Ruby (program text, whose escapes the Bash tool may change) or `tee`, or the chain redirects to a file (`2>&1` and `/dev/null` don't count). Commands before it on the line are not judged, so `python a.py > b.txt && git commit -F - <<EOF` passes.
- Perl, Node and Ruby were never seen in a mistake: blocked as the same failure, for no extra cost.
- Planted bugs: 6 of 7 caught at first; the missed one (reading the whole line, not the holder's chain) got a test, then was caught. The hook blocked a `cat >>` to this log while it was being written.

### `sched-wake`: sleeping and waking across cores, the scheduler's fourth stage (Dec 4-5, 2026)

- Linux's `try_to_wake_up` in its order and with its barriers: a thread's state, on-queue and on-core kept apart, a wake lock a thread. A wake runs under the other core's lock when that core is busy and shares the cache, else goes on its lock-free wake list, kicked on the reschedule vector (0xfd), as Linux 5.7 did.
- EEVDF's wake-up preemption with `PREEMPT_SHORT` and the next buddy; wait queues with Linux's semantics (exclusive waiters at the tail, autoremove, `waitEvent`).
- Unit tests run Windows threads as cores (`tests/fake_core.c`). `boot-wake-test`: 10,000 round trips between CPUs 1 and 2 in 81-96 ms; a woken thread preempting CPU 3's spinner in about 0.8 ms.
- The stall (stage 2): about 1 boot in 100 under load, a new thread on an idle core never started. Alone it passed 40 in a row; found by booting six at a time with the kick's handler recording what it interrupted: halted in idle, interrupts on, the preemption count 1. The spinlock's slow path took the lock by `spinTryLock`, raising the count a second time; Linux's `queued_spin_trylock` takes the word alone, as `spinTryAcquire` now does. 360 boots six-wide ran clean.
- A flaky test from stage 3 found on the way: it expected no preemption of a 100 ms spinner by a 2.1 ms thread, which `PREEMPT_SHORT` rightly preempts; now 0 failures in 300 runs.
- Stage 3: a thread made for another core took a stack from that core's cache, guarded only by the maker's preemption, racing that core's own give. Now only the running core's cache is touched, and stack and thread come from the maker, as Linux's fork; three tests, each failing before.
- Planted bugs: 32 caught at stage 1, the spinlock's two paths by two tests, 3 of 3 at stage 3.

### `sched-cores`: threads across cores, the scheduler's fifth stage (Dec 5, 2026)

- Stage 1, the cache each core shares: each core's last-level cache ID from its own CPUID as it arrives, as Linux's `llc_id` (Intel's leaf 4; AMD's by family, 0x8000001D from Zen 2; the die without TOPOEXT or an L3), then once all are up, Linux's `sched_init_smp`: one bitmap a cache and one a core's threads, shared by their members, in one allocation.
- QEMU's TCG reports no TOPOEXT on its AMD models, so they fall back to the die: `qemu64` on 2 packages gave 2 caches, `EPYC` 1. `boot-smp-test` (Skylake, leaf 4) checks 2 cores under 2 caches.
- Planted bugs: 11 in the cache ID and 6 in the maps, all caught; at first 2 were missed in each, the tests' numbers too kind (powers of two hide a count off by one; an offline core 4 led nothing), so the tests changed. Two plants first failed to build, a name left unused.
