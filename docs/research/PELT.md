# Load tracking: PELT

How busy each thread and each core has been, for the balance and placement now and the frequency's choice later. From Linux's PELT, FreeBSD's ULE, Haiku and Managarm. Written Dec 5, 2026, before the code; the plan for the roadmap's PELT item. The scheduler's own research: `docs/research/SCHEDULER.md`.

## Sources

- Linux (github.com/torvalds/linux, master of Dec 2026): `kernel/sched/pelt.c`, `pelt.h`, `sched-pelt.h` and its generator `Documentation/scheduler/sched-pelt.c`; in `fair.c`, `update_load_avg`, `attach_entity_load_avg`, `remove_entity_load_avg`, `util_est_update`, `post_init_entity_util_avg`, `cpu_util`, `group_has_capacity`, `group_is_overloaded`, `_nohz_idle_balance`, `nohz_newidle_balance`; in `core.c`, `sched_tick_remote`.
- FreeBSD (main): `sys/kern/sched_ule.c`. Haiku (master): `src/system/kernel/scheduler/scheduler_common.h`, `scheduler_cpu.cpp`, `scheduler_thread.h`. Managarm (master): `kernel/thor/generic/load-balancing.cpp`, `thor-internal/load-balancing.hpp`, `load-tracking.hpp`, `thread.hpp`. Asterinas: not read for this.

## Linux's PELT

- **The sum:** time in units of 1024 ns, periods of 1024 units (~1 ms). A period i periods old counts y^i, y^32 = 1/2, so 32 ms back counts half [read]. Three sums: load (time queued, times the weight for its average), runnable (time wanting to run), util (time running), each unit worth 1024 in the last two.
- **The averages** are each sum over the most it can hold at this point of the period, `LOAD_AVG_MAX - 1024 + period_contrib`, so the unfinished period does not read as idle: "unwanted oscillation in the range [1002..1024[" otherwise [read]. A thread always running reads 1024; one running half the time about 512.
- **The arithmetic:** `decay_load` is a shift for each 32 periods and one 32-bit table product for the rest, 0 past 2016 periods. `accumulate_sum` splits the time since the last update into the old period's rest (aged), whole periods (the series' total less its tail and first term), and the new period's units [read].
- **Constants:** `LOAD_AVG_MAX` 47742, from the generator's integer recurrence `max = max y + 1024` with y as a 32-bit fraction, 0.1% under the real series' 1024 / (1 - y) = 47788; the table is (2^32 - 1) y^n rounded down [read; both worked out again in our tests].
- **A queue's averages** are its threads' summed, sleeping ones included: a thread asleep stays attached to its core, its share fading, so a core briefly idle is not taken for free [read].
- **When:** each thread's and its queue's averages are updated at enqueue, dequeue, the switch (`set_next_entity`, `put_prev_entity`) and each tick (`entity_tick`) [read]. Averages only change when a period ends.
- **Moving a thread** (`migrate_task_rq_fair`): its averages are brought up to its old queue's last update, added to that queue's `removed` sums under a small lock, and taken off at the queue's next update; the thread is attached to its new queue with its averages aligned to that queue's period [read].
- **A new thread** starts with load at its weight ("seen as heavy tasks until they get a chance to stabilize") and util at its queue's util per unit of load times its weight, capped at half the core's unused capacity: 512, 256, 128... for successive threads on an empty core [read].
- **util_est:** at each sleep, a thread's util is folded into an average weighted 1/4 for drops and taken whole for rises, skipped within 1% or when it did not get the time it wanted; a core's util for balancing is the larger of its util and its queued threads' estimates, so a thread back from a long sleep counts at its last size [read].
- **Frequency and capacity invariance:** `clock_pelt` runs slower on a slower core or at a lower frequency, so util measures work, not time; synced to the real clock when idle [read].

## Linux without a tick

- **Busy cores without a tick** (`nohz_full`) get `sched_tick_remote` once a second from another core: "This arbitrary frequency is large enough to avoid overload but short enough to keep scheduler internal stats reasonably up to date" [read]. Their averages may be a second stale.
- **Idle cores' blocked load** (sleepers fading on them) is decayed by another core: a busy core's tick sets `NOHZ_STATS_KICK` every 32 ms (`LOAD_AVG_PERIOD`) while any idle core has some, waking one idle core to update them all; a core about to idle may do it instead (`nohz_newidle_balance`) [read].

## Others

- **FreeBSD's ULE** balances by thread counts (`tdq_load`); its CPU share (`sched_pctcpu_update`) is over about 10 s (`SCHED_TICK_SECS` 11, decay 10/11 a second), for display [read].
- **Haiku** measures each core's load over fixed intervals (`kLoadMeasureInterval`) and a thread's needed load; thresholds at 20, 55 and 70% of full [read].
- **Managarm** keeps a continuous exponential average (half-life 2^29 ns, ~537 ms) of runnable and running time per thread and per CPU; "the sum of several averages (at the same time) can be advanced using only that sum and the sum of the signals; this is exact (up to rounding) as long as none of the signals changes". A CPU's load sits in a seqlock and is read as of now (`currentLoad(now)`, `_averagesAt`), with no remote ticks [read].

## The plan

- **Linux's PELT, its arithmetic followed:** the same averages and constants, so Linux's balancing rules (`cpu_util`, `group_has_capacity` with its margins) carry over with their tuning.
- **Read as of now, as Managarm:** a queue's state (its weights, runnable count, running thread) changes only at its updates, so a reader works its averages out to now from the last update, exactly. No idle core is woken to decay blocked load and no busy core gets a remote tick, against Linux's 32 ms kicks and 1 Hz remote tick; a seqcount guards the reader against a half-written update.
- **Stages** (`ROADMAP.md`): the arithmetic, pure; the averages kept at each event of the queue; placement and the balance weighing them.
- **Not yet:** frequency and capacity invariance (every core full speed, 1024) until the frequency's choice; capacity taken by real-time and deadline threads until their classes; interrupt time out of the threads' clock (`IRQ_TIME_ACCOUNTING`) on its own roadmap line.
- **Cost:** a PELT update at each queue, dequeue and switch, as Linux's: a few products, a decay only when a period ended; a reader a decay per sum.
