# Threads and the scheduler

How the kernel should run threads: what a thread holds, the switch between two, EEVDF's choice of the next one, cores sharing the work, sleeping and waking, and the idle core that costs nothing. From Linux, FreeBSD's ULE, Haiku, Managarm, Asterinas, scx_lavd and BORE, and the EEVDF paper. Written Dec 4, 2026, before the code; the plan for phase 4's first step.

Tags: **[read]** is stated in a source, **[inf]** is our inference, **[unverified]** was recalled or summarised, not read in the source itself.

## Sources

- Linux (github.com/torvalds/linux, master of Dec 3, 2026, the 7.4-rc6 era): `kernel/sched/fair.c`, `core.c`, `idle.c`, `sched.h`, `features.h`, `syscalls.c`, `topology.c`; `kernel/time/tick-sched.c`, `kernel/Kconfig.hz`, `kernel/Kconfig.preempt`; `arch/x86/entry/entry_64.S`, `arch/x86/kernel/process.c`, `process_64.c`, `arch/x86/include/asm/switch_to.h`, `current.h`, `preempt.h`, `fpu/sched.h`, `arch/x86/kernel/fpu/`; `kernel/fork.c`; `include/linux/sched.h`, `wait.h`; `Documentation/scheduler/sched-eevdf.rst`, `Documentation/timers/no_hz.rst`; `drivers/idle/intel_idle.c`.
- Stoica, Abdel-Wahab et al., "Earliest Eligible Virtual Deadline First", TR-95-22 (revised Jan 26, 1996). LWN 925371 (Mar 2023) and 969062 (Apr 2024); LWN 1097209 (Oct 2026, LAVD).
- FreeBSD (main): `sys/kern/sched_ule.c`, `sys/amd64/amd64/cpu_switch.S`, `fpu.c`; Roberson, "ULE: A Modern Scheduler for FreeBSD", BSDCon 2003.
- Haiku (master): `src/system/kernel/scheduler/`, `arch/x86/arch_thread.cpp`, `headers/private/kernel/arch/x86/64/cpu.h`, `arch/x86/64/interrupts.S`.
- Managarm: `kernel/thor/generic/schedule.cpp`, `kernel/thor/arch/x86/stubs.S`. Asterinas: `kernel/core/src/sched/sched_class/`, `ostd/src/arch/x86/task/switch.S`.
- sched-ext/scx `scheds/rust/scx_lavd/` and Changwoo Min's LPC 2024 slides; github.com/firelzrd/bore-scheduler. Costs: Bendersky (2018), Tsuna (2010-13), Biggers on LKML (Apr 2024).

## A thread and its stack

- **Linux:** kernel stacks of 16 KiB (`THREAD_SIZE_ORDER 2`; 32 KiB with KASAN), from vmalloc with guard pages (`VMAP_STACK`, default y) [read]. Two freed stacks kept a core (`NR_CACHED_STACKS 2`), as "vmalloc() is a bit slow, and calling vfree() enough times will force a TLB flush"; a reused one is zeroed [read]. `STACK_END_MAGIC 0x57AC6E9D` at the stack's end [read]. The thread's data lives in `task_struct`, never on the stack (`THREAD_INFO_IN_TASK`) [read].
- **`current`:** a per-core pointer read through GS (`current_task`), written by the switch; `pcpu_hot` is gone from master [read].
- **Ours:** the same: 16 KiB stacks from our vmalloc, the guard page below each (our #DF already runs on its own IST stack and names the stack hit), two cached a core; a `PER_CORE` pointer to the running thread. Cost grows with threads alive: 16 KiB plus the struct each [inf].

## The switch

- **Linux's `__switch_to_asm`:** pushes the six callee-saved registers (rbp, rbx, r12-r15), stores rsp in the old thread, loads the new one's, fills the return stack buffer where the CPU needs it (Spectre-RSB), pops six and jumps to `__switch_to` in C, whose `ret` returns on the new stack [read]. Nothing else: the caller-saved registers are already saved by the C call, the flags by the caller's state [read].
- **A new thread** gets a frame (`inactive_task_frame`) whose return address is `ret_from_fork_asm` and whose rbx and r12 carry the function and its argument; a frame-pointer chain ending there stops the unwinder [read].
- **`__switch_to`:** FS and GS bases (by `wrfsbase` with FSGSBASE), PKRU only when it differs ("PKRU writes are slightly expensive"), `current`, the stack's top a core reads at entry; the I/O bitmap only invalidated, rebuilt on return to user [read]. Native Linux never writes TSS.rsp0: it points at a constant per-core trampoline stack, from which entry moves to the thread's [read]. **FreeBSD and Haiku** write rsp0 on every switch [read].
- **Address spaces:** a kernel thread borrows the last one (`active_mm`), so switching to it leaves CR3 alone [read]; Haiku also swaps CR3 only when the tables differ [read].
- **Managarm** saves a full register image and resumes every context by `iretq`; **Asterinas** saves the six into a struct, as Linux, and returns by `ret` [read].
- **Cost:** a thread switch measured at 1.1-1.5 us pinned, ~2.2-3 us across cores (Nehalem to Haswell, futex or pipe ping-pong, which includes the system calls) [read]; with cache refills from a large working set ~30 us [read].
- **Ours:** Linux's: six registers pushed, rsp swapped, a C half for the rest; the new thread's frame as Linux's; kernel threads keep CR3. Until a trampoline stack exists, rsp0 written each switch as FreeBSD, one store to the core's TSS. The RSB fill is decided with user mode, where the attack lives [inf].

## FPU and vector registers

- **Linux:** the kernel itself does not use them; a switch away from a user thread saves its state (eagerly), but the next thread's is loaded only on its return to user (`TIF_NEED_FPU_LOAD`), and not at all when the registers still hold it: "valid if the fpu->last_cpu matches the CPU, and the fpu_fpregs_owner_ctx matches" [read]. So user, kernel thread, same user costs no restore [read].
- **The instruction:** XSAVES, else XSAVEC, else XSAVEOPT, else XSAVE, chosen once at boot; FXSAVE before [read]. Lazy switching (CR0.TS and #NM) is gone from Linux (4.10) and FreeBSD (2019): vector code is everywhere, and LazyFP leaked through it [read; the CVE's link unverified].
- **Size:** 832 bytes with AVX, ~2.7 KB with AVX-512, ~11 KB with AMX [unverified, SDM offsets]; AMX only after `arch_prctl(ARCH_REQ_XCOMP_PERM)`, its first use trapping by XFD to grow the buffer [read].
- **Cost:** a save and restore pair ~90 ns with xmm state, ~270 ns ymm, ~290 ns zmm (Sapphire Rapids) [read].
- **Ours:** none in this step: the kernel is built without SSE and kernel threads have no vector state. With user mode: Linux's eager save, restore on return to user, skipped when the core still holds it; the thread keeps a pointer to its area, sized from CPUID [inf].

## EEVDF: the choice

The paper's rule: "A new quantum is allocated to the client that has the eligible request with the earliest virtual deadline" [read]. Linux 6.6 replaced CFS with it; 6.12 completed it (delayed dequeue, custom slices) [read].

- **Virtual time:** each thread's `vruntime` grows by its run time × 1024 / its weight (`calc_delta_fair`) [read]. Weights by nice: nice 0 = 1024, each step ×1.25 ("a gentle 10% change"), from 88761 (nice -20) to 15 (nice 19); SCHED_IDLE weight 3 [read].
- **Lag:** what a thread is owed: lag_i = w_i (V - v_i), where V is the weighted average of every queued thread's vruntime; lags sum to zero [read]. **Eligible** when lag >= 0 [read].
- **V without overflow:** kept as Σ (v_i - v0) w_i and Σ w_i, with v0 (`zero_vruntime`) moved to follow V; keys stay ~44-45 bits [read]. The running thread is not in the tree; its term is added when V is read [read].
- **Eligibility without division:** "using 'avg_vruntime() > se->vruntime' is inaccurate due to the loss in precision caused by the division", so Linux compares Σ (v_j - v0) w_j >= (v_i - v0) Σ w_j in 128 bits [read].
- **The deadline:** vd_i = ve_i + r_i / w_i: the slice r scaled by weight [read]. Base slice 0.70 ms × (1 + log2(min(cores, 8))): 2.8 ms on 8+ threads, 2.1 ms on 4 [read]. A thread may ask for its own slice (`sched_setattr`'s `sched_runtime`), clamped silently to 100 us-100 ms [read].
- **The tree:** sorted by deadline; each node keeps its subtree's smallest vruntime (and smallest and largest slice) [read]. `pick_eevdf`: the leftmost if eligible; else walk down, left while the left subtree's smallest vruntime is eligible ("eligible entities in left subtree are always better choices, since they have earlier deadlines"), this node if eligible, else right [read]. O(log n).
- **Keeping the slice:** RUN_TO_PARITY lets the running thread finish its slice (or reach zero lag) before another eligible one takes over, capped by the shortest queued slice [read].
- **Waking up (placement):** a thread keeps its lag across sleep (PLACE_LAG), clamped to ±(the largest queued slice + a tick) [read]. Joining moves V, so the lag is first inflated by (W + w_i) / W to come out preserved [read]. A new thread starts with half a slice's deadline: "existing tasks will be, on average, halfway through their slice" [read].
- **Delayed dequeue:** a thread that sleeps while owing time (negative lag) stays in the tree, marked, until it would be picked; this "prevents tasks from exploiting the system by sleeping briefly to reset their negative lag" [read]. The paper's strategy 3 does the same with a zero-length request [read].
- **Wake-up preemption:** a waking thread preempts when the pick, with the slice protected, is it; one with a shorter slice than the running one may cut its slice short (PREEMPT_SHORT); BATCH and IDLE threads never preempt [read].
- **The bound:** in a steady system, -r_max < lag < max(r_max, q) for every thread, tight; with no request above a quantum, -q < lag < q (Theorem 1, Corollary 2) [read].
- **Groups:** since 7.3 Linux runs one flat EEVDF queue a core, cgroups folding into an effective weight (`h_load`); up to 7.2, a tree a cgroup level [read].
- **Ours:** Linux master's EEVDF as described, flat, one queue a core, in plain C under `sched/` with no hardware, so the Windows tests drive it with a fake clock. The tree is our `lib/rbtree.h`, augmented with the three values. 128-bit products by Clang's `__int128`, which builds for both targets (`time/clock.c` had one already) [read]. Weights unscaled: Linux's extra x1024 (`scale_load`) serves cgroup shares, so its overflow fallback (`PARANOID_AVG`, off by default) is not needed [read; inf]. Cost: O(log n) a pick, wake or sleep, n the core's runnable threads [inf].

## Classes and Linux's interface

- **Order:** stop > deadline > real-time > fair > sched_ext > idle [read]. Policies: NORMAL 0, FIFO 1, RR 2, BATCH 3, (4 reserved, EINVAL), IDLE 5, DEADLINE 6, EXT 7; FIFO and RR priorities 1-99, the others 0, else EINVAL; RR's slice 100 ms [read].
- **Starvation:** fair threads get 50 ms of every 1000 ms a core through a deadline server, replacing real-time throttling [read].
- **Ours:** the fair class and an idle thread a core in this step, behind a class interface ordered as Linux's; FIFO and RR when `sched_setscheduler` arrives (Steam's audio and Wine's threads ask for them) [inf; rtkit's use unverified].

## The tick, or none

- **Linux** stops the tick on an idle core (NO_HZ_IDLE), and with NO_HZ_FULL on a core with one runnable thread (`sched_can_stop_tick`: "For CFS, if there's more than one we need the tick for involuntary preemption") [read]. What keeps it: RCU, irq_work, statistics, kept by a remote 1 Hz tick [read]. HZ defaults to 250; 1000 "is the preferred choice for desktop systems"; CachyOS uses 1000 [read].
- **HRTICK:** a one-shot timer for the slice's end, armed only `if (rq->cfs.h_nr_queued > 1)`; on by default since Feb 2026 where re-arming is deferred [read].
- **Managarm** has no tick: "Disable preemption if there are no other threads", else a deadline 10 ms on [read].
- **Ours:** no periodic tick at all. When a core has more than one runnable thread, an event on its timer queue for the running slice's end; with one or none, nothing armed. Run time is counted at each switch, wake and expiry from the clock. Cost grows with contended cores only [inf].

## Kernel preemption

- **Linux on x86** now offers only full preemption and LAZY, which delays fair-class preemption to the next tick (on average half a tick) and preempts at once for real-time classes [read]. Linux's direction: "completely remove voluntary preemption and cond_resched()" [read].
- **Where:** at `preempt_enable` when the count reaches zero with a reschedule pending, and on an interrupt's return to kernel code with a zero count [read]. The count is per core, with the reschedule bit folded in inverted so one `dec` tests both [read].
- **Ours:** full preemption, a per-core count with the folded bit; spinlocks raise it. LAZY needs a tick we do not have [inf]. PREEMPT_RT's sleeping locks and threaded interrupts cost throughput games do not need [inf].

## Sleeping and waking

- **The waiter:** state set, with a barrier, before testing its condition, then schedule; the waker sets the condition and wakes, with a full barrier before reading the state, so no wakeup is lost [read]. A lockless waker needs `smp_mb()` before `waitqueue_active` [read].
- **The old core's stack:** a thread may not run on another core while the old one is still on its stack: Linux spins on `on_cpu` (`smp_cond_load_acquire`), cleared by `smp_store_release` after the switch [read]; FreeBSD spins on `blocked_lock` in `cpu_switch` [read].
- **Remote wakes:** where cores share no cache, or the target is idle, Linux queues the wake on the target's list and sends an IPI rather than take its run queue's lock [read]. A core idling in MWAIT on its own flags line wakes on the write, no IPI [read].
- **One vector:** Linux 5.7's `scheduler_ipi` drained the wake list on the reschedule vector; 5.8 moved it to the call-single queue, shared with Linux's other cross-core calls [read].
- **Ours:** Linux's ordering and `on_cpu`; wait queues with Linux's semantics; a wake list a core, kicked on the reschedule vector as 5.7 (our call machinery carries no threads), when the target is idle or shares no cache; MWAIT idle later, with the C-state choice [inf].

## Cores sharing the work

- **Linux's placement on wake:** the previous core if idle and cache-sharing; else a **whole idle core** before an idle sibling of a busy one (`select_idle_core`, `has_idle_cores`), the scan bounded [read]. Task "hot" within 500 us of running is not pulled (`sysctl_sched_migration_cost`); SMT siblings never count as cold [read].
- **Pull on going idle** (`sched_balance_newidle`): skipped when the core's average idle is below the measured cost of balancing [read]. **Periodic balance** from busy cores only; an idle core is kicked by IPI to balance for the tickless ones, preferring "a CPU whose entire core is idle" [read]. FreeBSD steals on idle and balances every 0.5-1.5 s [read]; Managarm steals on idle [read]; Asterinas only places at wake [read].
- **The machines:** the 7800X3D is one 16-thread cache domain (SMT, then one MC); the laptop is 2 cores × 2 [read; inf].
- **Ours:** placement as Linux's (previous core, whole idle core, idle sibling, least loaded); a pull when a core is about to idle, bounded by its measured cost; an overloaded core's slice timer kicks one idle core to pull. Idle cores do nothing [inf].

## Games

- **scx_lavd** (Valve): "latency criticality" from how often a thread wakes others and waits on them, setting nearer deadlines; slices from a 10 ms target, 0.5-5 ms [read]. Steam Deck, Forza Horizon 5 recording: 59 FPS and 46 stutters against EEVDF's 58 and 87 [read]. Game threads run "a few 100s usec on average"; `futex` is games' most common system call [read].
- **BORE:** EEVDF plus a "burstiness" score from CPU time used since the last sleep, scaling weight and slice ~1.25× a step [read]; no published frame times found [unverified].
- **ULE:** interactivity from sleep against run time, threshold 30 of 100 [read]. **Windows:** boosts the foreground window's process [read].
- **Ours:** not in this step. EEVDF first, measured with frame-time traces; a game mode (lavd's signals) later on the roadmap's own line [inf].

## The plan

Stages on the roadmap, each with its tests seen to fail first:

1. **Threads and the switch:** the thread, its guarded stack and cache, the switch, a new thread's first frame, `current`, an idle thread a core; a boot test of threads yielding on one core.
2. **EEVDF's queue, pure:** weights, V, eligibility, the augmented tree, pick, placement and lag, delayed dequeue, deadlines; unit tests with a fake clock, the paper's lag bound checked.
3. **The scheduler on a core:** `schedule`, the run queue's lock, the slice's timer only under contention, the preemption count, preemption on an interrupt's return; spinlocks raise the count.
4. **Sleeping and waking:** wait queues, `on_cpu`, wakes across cores by a wake list and IPI, wake-up preemption.
5. **Several cores:** placement on wake, a pull before idling, an overloaded core kicking an idle one; threads exiting, stacks freed.
6. **Settings and a stress test:** the base slice on the command line; threads waking and sleeping across every core.
