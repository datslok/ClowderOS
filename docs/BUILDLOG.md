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
| [docs/buildlog/phase-3-part-5.md](buildlog/phase-3-part-5.md) | Phase 3 from the slab's own drain to its close: the TLB shootdowns, KASLR, the reseed, serial commands, the shared timer, the laptop on both timers, the review |
| This file | Phase 4 from the threads on |

---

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

### `heredoc-empty`: the heredoc hook sees an empty body and an unclosed one (Dec 5, 2026)

- The pattern needed a line between `<<'EOF'` and `EOF`, so `python - <<'EOF'` with an empty body passed the hook and Python hung at its prompt for 2 minutes, twice (`docs/MISTAKES.md`).
- The body is now optional, and a heredoc without its closing word ends at the command's end, as bash reads it. `<<<` (a here-string, one word) is kept out: with an open end it would otherwise read as a heredoc.
- The backslash check reads the body with `partition`, as a heredoc with no line break has no second part to index.
- Planted bugs: 4 of 4 caught (the here-string, the required body, the required closing word, the index).

### `sched-wake`: sleeping and waking across cores, the scheduler's fourth stage (Dec 4-5, 2026)

- Linux's `try_to_wake_up` in its order and with its barriers: a thread's state, on-queue and on-core kept apart, a wake lock a thread. A wake runs under the other core's lock when that core is busy and shares the cache, else goes on its lock-free wake list, kicked on the reschedule vector (0xfd), as Linux 5.7 did.
- EEVDF's wake-up preemption with `PREEMPT_SHORT` and the next buddy; wait queues with Linux's semantics (exclusive waiters at the tail, autoremove, `waitEvent`).
- Unit tests run Windows threads as cores (`tests/fake_core.c`). `boot-wake-test`: 10,000 round trips between CPUs 1 and 2 in 81-96 ms; a woken thread preempting CPU 3's spinner in about 0.8 ms.
- The stall (stage 2): about 1 boot in 100 under load, a new thread on an idle core never started. Alone it passed 40 in a row; found by booting six at a time with the kick's handler recording what it interrupted: halted in idle, interrupts on, the preemption count 1. The spinlock's slow path took the lock by `spinTryLock`, raising the count a second time; Linux's `queued_spin_trylock` takes the word alone, as `spinTryAcquire` now does. 360 boots six-wide ran clean.
- A flaky test from stage 3 found on the way: it expected no preemption of a 100 ms spinner by a 2.1 ms thread, which `PREEMPT_SHORT` rightly preempts; now 0 failures in 300 runs.
- Stage 3: a thread made for another core took a stack from that core's cache, guarded only by the maker's preemption, racing that core's own give. Now only the running core's cache is touched, and stack and thread come from the maker, as Linux's fork; three tests, each failing before.
- Planted bugs: 32 caught at stage 1, the spinlock's two paths by two tests, 3 of 3 at stage 3.

### `sched-cores`: threads across cores, the scheduler's fifth stage (Dec 5, 2026)

- Stage 1, the cache each core shares: each core's last-level cache ID from its own CPUID as it arrives, as Linux's `llc_id` (Intel's leaf 4; AMD's by family, 0x8000001D from Zen 2; the die without TOPOEXT or an L3), then once all are up, Linux's `sched_init_smp`: one bitmap a cache and one a core's threads, shared by their members, in one allocation. QEMU's TCG reports no TOPOEXT on its AMD models, so they fall back to the die (`qemu64` on 2 packages gave 2 caches, `EPYC` 1); `boot-smp-test` (Skylake, leaf 4) checks 2 cores under 2 caches. Planted bugs: 11 in the cache ID and 6 in the maps, all caught; at first 2 were missed in each, the tests' numbers too kind (powers of two hide a count off by one; an offline core 4 led nothing), so the tests changed.
- Stage 2, placement on wake: Linux's `select_task_rq_fair` wake path step by step (`wake_wide`, `wake_affine`, `select_idle_sibling` with its whole-idle-core flag), load as the queue's weights (`cfs_rq->load`, added to `fair.c`) until PELT, threads by `threadCreateOn` bound. A new thread's first core (Linux's fork placement) went on the roadmap with PELT.
- The first thread to move found two kernel bugs, each a hang: a thread resumed inside the `schedule` it slept in let go of its old core's lock (now the core is looked up after the switch, as Linux's `finish_task_switch`), and `threadStart` exited through its first queue (yield and exit now take this core's queue). And one in the tests' fakes: the compiler kept a `thread_local`'s address across a call, so a thread waking on another Windows thread wrote its old one's preemption count (15 hangs in 20 runs, then 0 in 30, once reached through a call).
- `boot-wake-test`: a thread free to move, asleep on busy CPU 3, wakes on idle CPU 1 (with placement planted out, on CPU 3). Planted bugs: 20 in placement caught (11 missed at first: 6 tests added, 2 untestable checks of Linux's kept with a comment, 1 redundant one dropped), 3 in the load, 3 in the new topology fields, 4 in the move itself (the two bugs among them).
- Stage 3, the pull before idling: Linux's `sched_balance_newidle` and the newly idle path of `sched_balance_rq` (`sched/balance.c`), groups weighed in threads until PELT, one thread a pull as with `CONFIG_PREEMPTION`, bounded per core by its idle average against each level's measured cost. A machine level (the topology's online map) joined SMT and the cache, for cores under different caches.
- Reading Linux's code changed two plans: a moving thread must never look asleep to a lockless waker (Linux's `TASK_ON_RQ_MIGRATING`; here `fairMigrate` keeps `onQueue` set, and a waker re-checks the queue under its lock), and a level's groups come from the topology level below even where that level was dropped for this core (`cpu_attach_domain` drops degenerate domains after building groups), which the first version got wrong.
- Planted bugs: 46 in the balance caught, 29 at first (10 tests added after, and one of two cores pulling through the real `schedule`); 12 of Linux's checks no result shows, named in comments; 15 in the list, the move, the hooks and the online map. Eight plants first failed to build on a name left unused (`docs/MISTAKES.md`, now 24).
- Stage 4, the kick to an idle core: Linux's NOHZ idle balancing (`sched/nohz.c`): an idle map, the check at the slice timer's expiry (only overloaded cores have one), a wholly idle core kicked at most once a millisecond, which balances for every idle core due from its idle loop; the balance gained Linux's `CPU_IDLE` rules (per-level interval, `should_we_balance`, several threads up to the imbalance, failures freeing a cache-hot thread). Two choices of ours: a core going idle moves the next balance forward itself, not by Linux's `NOHZ_NEXT_KICK` interrupt to an idle core; every core starts in the idle map, as one that never ran a thread would else never be marked (a boot-test plant showed nothing spreads without it).
- `boot-balance-test`: four spinners made on CPU 0 of 4 end on four CPUs in 7-12 ms (9 kick checks, 5 kicks, 3 balance passes on the first run). Planted bugs: 18 in `nohz.c`, 19 in the balance (2 missed at first: one test's setup could not show the move, and a core told to stop had no test; both fixed), 4 in `thread.c`, 2 in the boot (the idle loop's hook, the start's marking), all caught. Found on the way: 5.3's comment that a newly idle core never moves load was wrong, so a delayed thread's move (Linux's, when moving load) is a gap.
- Stage 5, a thread's lifetime: a waker could unlock a thread's wake lock after that thread ran on another core, exited and was freed. Now a reference count (Linux's `get_task_struct`, saturating as `refcount_t` in the new `lib/refcount.h`) keeps the struct while held, the stack given back at exit; and the dead state is set under the wake lock (`set_special_state`), as reading Linux showed that lock guards against a waker writing over the dead state, not the free. Planted bugs: 8 in the count, 6 in `thread.c`, all caught. Linux's RCU-delayed free waits for process IDs (`ROADMAP.md`).

### `sched-stress`: the base slice a setting, and a stress test of sleeping and waking, the scheduler's sixth stage (Dec 5, 2026)

- Stage 1, `sched_base_slice_ns=`: Linux has no boot word for the base slice, only its debugfs `base_slice_ns`, a value used as written (`debug.c`, `debugfs_create_u32`); ours takes the same meaning from the command line, bounded by Linux's 100 us to 100 ms for a thread's own slice. `tunable_scaling` left out: it only scales the default. `boot-slice-test` first asked for 5 ms, which left 3 and 2 turns in the preemption test's 50 ms (one thread holds a lock for 3 slices), so it asks for 2 ms. Planted bugs: 2 in `fairBaseSlice` (unit tests), 1 in the kernel's call (the boot test), all caught.
- Stage 2, Linux's hackbench (`sched/stress.c`): senders and receivers through 4-message mailboxes woken as Linux's pipes, every message checked once and in order; `waitEventExclusive` added for its senders. `boot-wake-stress-test`: 64 threads, 51200 messages, ~32000 wakes in 37-70 ms on 4 CPUs. First sized 2 groups of 4 (35 ms), then grown to the maxima. Its first form waited by halting the boot core, and half the boots took ~820 ms more: nothing woke CPU 0 when the last worker ended elsewhere; a coordinator thread sleeping on the workers' `ended` queue fixed it (20 of 20 boots after). Measured on the way: making 64 threads takes ~65 ms under TCG, as long as their whole run.
- Planted bugs: 11 in `stress.c`, 1 in `wait.h`, all caught after two tests changed (an out-of-order mailbox filled by hand; 8 senders a box, as only then does a missing next writer's wake hang). Against the scheduler: a waker not waiting for a thread's old core to leave its stack, which only a deterministic test caught before, fails 4 of 5 stress boots.

### `pelt-math`: PELT's arithmetic, the load tracking's first stage (Dec 5, 2026)

- Research first (`docs/research/PELT.md`): Linux keeps averages fresh by its tick, a once-a-second remote tick for busy tickless cores (`sched_tick_remote`) and a 32 ms kick waking an idle core to decay idle cores' blocked load (`NOHZ_STATS_KICK`). We have no tick anywhere, so a queue's averages are read as of now instead (`peltQueueAt`), exact as a queue changes only at its updates. Managarm, read on the way, does the same with a seqlock.
- Linux's arithmetic followed in `sched/pelt.c`: its table and `LOAD_AVG_MAX` (47742), each worked out again in the tests from the generator's formula; a 128-bit product for its `mul_u64_u32_shr`.
- The tests compare with the definition in floating point, unit by unit, over random threads and a random queue: within 4 and 0.5%. The decay's first bound (2^-31 of the value) was too tight: the table loses up to 2^-32 twice, against entries at least half of 2^32.
- Planted bugs: 20 of 20 caught (one first failed to build on an unused parameter).

### `pelt-track`: the averages kept at each event, the load tracking's second stage (Dec 5, 2026)

- Linux's hooks followed in `sched/fair.c` (`update_load_avg` and its flags, `attach`/`detach_entity_load_avg`, `util_est_update`, `post_init_entity_util_avg`, `migrate_task_rq_fair`), each read in Linux's source before the design was shown.
- Read as of now needs a queue's inputs unchanged between events, so each event brings the averages to now before its change and publishes average and inputs after, under a new sequence count (`arch/seqcount.h`). A private copy written under the lock and published at the end keeps the write section to 12 stores.
- Ours where Linux makes do: a thread woken onto another core is aged to now exactly (Linux guesses an idle core's missed time); readers take off what moved away at once (Linux shows it until its next stats kick); running counts a queued thread only, as our pull before idling runs while Linux's `h_curr` still names the sleeper; an exiting thread is detached under the lock at once. The removed sums are atomics, not Linux's small lock.
- No update at the slice's end: one long step or many short ones give the same sums.
- A first test compared averages and failed by up to 1.4%: averages are only worked out at a period's end, so a queue updated often runs a period ahead of a thread. The sums match within two average units a thread; the test compares those.
- A `FairEntity` grows from 136 to 200 bytes.
- Planted bugs: 46 of 46 caught, after 5 first missed (the sum floor, the attach's load per weight, util_est's flag, its delayed cases) and the tests were sharpened; 12 first failed to build on unused names, rerun once the script rebuilt them with those as warnings. The new cross-core wake check and the seqcount race ran 200 times together, with no failure.

### `plant-tool`: the plant script kept in the repo (Dec 6, 2026)

- Each feature had written its own plant script in the scratchpad. It was lost twice with its scratchpad, and each new copy lacked the earlier fixes: `docs/MISTAKES.md` had 37 plants failing to build on unused names, a restore failing on a locked file, a crash reading stderr only. Now one tool, `tools/plant.py`, with its tests.
- Plants are plain text, not Python strings, so code is pasted verbatim: earlier `\n` escapes in plant lists matched nothing.
- Old code matches whole lines only, exactly once. Python's `str.count` missed a match sharing its line break with the one before (two `b;` lines counted once); the unit test caught it at the first run.
- Added beyond the design: the named tests are run once before any plant, as tests already failing would make every plant look caught; and each file is put back before the next plant, so a plant in a second file is tested alone.
- Its tests (19) fake the build and the test run. Planted bugs in the tool: 17 of 17 caught, after the put-back between plants first missed and a test with two files was added.
- A trial on `pelt-track`'s code: 4 plants, the unused-name rebuild caught a plant leaving `estimate` unused, a bad plant reported, `fair.c` back byte for byte and no backup left.

### `suite-pinned`: the visible runner leaves 2 cores free (Dec 6, 2026)

- The suite's QEMUs took enough of the machine that the user's call lost packets. Lowering a running suite to Idle priority freed the call, but `boot-slice-test` then saw 2 turns of 3 in its 50 ms and panicked: its clock is real time, and QEMU waited behind other programs.
- So pinning, not priority: the runner pins itself to all cores but 2 before it starts anything, and Windows passes the pin to all it starts. The suite keeps normal priority on its cores, so every run sees the same machine.
- Checked by a child process started after the pin: same mask as the runner's, all but the last 2 cores' threads; in the first pinned run every QEMU and `make` carried it.
- That run went on during the user's call and passed, all 59 boot tests, `boot-slice-test` included.

### `pelt-balance`: placement and the balance weigh PELT, the load tracking's third stage (Dec 6, 2026)

- Every count the balancer used becomes Linux's PELT measure: group load, util and runnable summed from each core's averages as of now; overloaded and has-capacity by Linux's margins (110% within a core, 117% above); the source queue by load or boosted util; a thread's share by its load average or `task_util_est`; the wake's weighing by `cpu_load`, the thread's own load taken off its previous core.
- Read in Linux's `fair.c` first: `LB_MIN`, in the design shown, is off in Linux's `features.h`, so left out.
- Behaviour that changes: a group with more threads than cores is overloaded only when they use it, so light threads that mostly sleep no longer read as a crowd.
- Tests queued their threads on a frozen clock, where new threads read light (two on a core, util 768, below the margin). `fill` now queues them 400 ms back, so the averages read as of the clock have settled, without moving the clock that times the balance intervals.
- Two existing placement tests set only the previous core's weights; with the thread's own load taken off, their setups now count it in the previous core's load, as it is.
- Planted bugs: 22 of 22 caught, after 6 first missed: settled averages equal the weights, and `fairCoreUtil` had no direct test; cases of threads that slept, a just-woken core and unit tests of both util readers were added.
- `sched-cores.md` passed its 20 KB budget, so the pull and the kick moved to `sched-balance.md`.
- The queue's weight sum is no longer read without the lock, so its atomic stores became plain ones.

### `user-mode` stage 1: address spaces (Dec 6, 2026)

- Research first (`docs/research/USER_MODE.md`), from Linux's master of Dec 2026 and FreeBSD: the `syscall` entry, its two returns, interrupts from user mode, address spaces, the vector registers. Four stages on the roadmap; KPTI (the test laptop has Meltdown) and per-CPU speculation defences got lines of their own.
- Address spaces sit in `mm/`, below the scheduler that switches them; `proc/` will build processes on them. A space is Linux's `mm_struct`'s page-table part: a root copying the kernel half, user pages, one reference count.
- The kernel half's top-level entries never change after boot, as Linux's: the vmalloc area's 64 are made at boot (256 KiB), the only region that grows.
- Tables in the user half now carry the user bit at every level, as the CPU wants it at each; a leaf without it stays the kernel's whatever the tables above say.
- Kernel threads borrow the loaded space; a core holds a reference to it, let go after the switch, never under the queue's lock.
- One count, not Linux's two: a dead process's space lives until its core loads another (one a core at most); the split, with the cores to flush, waits for `exit_group` and `munmap` (its own roadmap line).
- The table-page count became atomic: spaces make and free tables on every core.
- A trace mistake: the first space test expected 2 references while the thread ran, but `runQueueAdd` preempts the idle thread at once, before the test let go of its own; the tests now add with preemption held.
- Planted bugs: 28 of 28 caught; the boot's `test-spaces` passed on its first run.

### `user-mode` stage 2: the `syscall` entry and the way back (Dec 6, 2026)

- The entry builds the interrupt stubs' frame, the number in the error code's slot, so everything returning to user mode reads one layout; the registers' macros moved to `arch/asm.h`, shared by the three assembly files.
- The kernel is position-independent, so an absolute `%gs:name` cannot link; Linux's own `PER_CPU_VAR` is `%gs:name(%rip)`, which fits our GS base (the copy's distance from the template) exactly.
- Every thread's stack now keeps 176 bytes at its top for the user frame, Linux's `task_pt_regs`, else a new user thread's first frames would lie under the frame it writes.
- Numbers and names generated from Linux's table at v7.4-rc5; the generator was a scratchpad script, the files carry their source. Holes go 337 to 423.
- `syscall/` is the top layer: the dispatch's glue, the work before returning, and user threads live there; the pure dispatch is unit-tested, the glue left out of the tests as `sched/`'s is, and the tests define the dispatch the entry's assembly calls.
- Interrupts in user mode wait for stage 3: one arriving there would run the kernel on the user's GS. The boot's program runs with interrupts off until then.
- A `.c` and a `.S` of one name make one object, so the boot's user programs are `user_programs.S`.
- Planted bugs: 24 of 25 first; dropping the table's last slot was missed, so a test puts a handler there. Two planted in the entry's assembly by hand (no user stack on `sysret`, a register lost) failed `boot-user-test` as they should.
- `boot-user-test` passed on its first boot.
