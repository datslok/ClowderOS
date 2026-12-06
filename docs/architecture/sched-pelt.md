# Load tracking

Covers: `src/sched/pelt.c`, `src/sched/pelt.h`, `tests/pelt_test.c`, `tests/fair_load_test.c`

How busy each thread and each core has been: Linux's PELT, its arithmetic followed, read as of now as Managarm's (the plan and its sources: `docs/research/PELT.md`). Built in stages (`ROADMAP.md`): the arithmetic, then the averages kept at each event of the fair queue (`sched/fair.c`), then placement and the balance weighing them (`docs/architecture/sched-balance.md`, `sched-cores.md`).

## The arithmetic

`sched/pelt.c`, Linux's `pelt.c` in our names: no clock, no locks; the caller passes the time.

- **The sums** (`struct PeltAverage`, Linux's `sched_avg`): time in units of 1024 ns, periods of 1024 units; a period's share counts y times the next newer one's, y^32 = 1/2. `lastUpdate` moves by whole units, so updates closer than a unit lose nothing.
- **An update** (`peltUpdate`, Linux's `___update_load_sum` then `___update_load_avg`) adds the time since the last one as spent with the load, runnable count and running flag unchanged, then recomputes the averages if a period ended; nothing counts while load is 0. Time going backwards only moves `lastUpdate`.
- **A thread** (`peltUpdateThread`): load 1 while queued, runnable 1 while queued and not delayed (asleep but kept queued owing time), util while running; its load average times its weight. **A queue** (`peltUpdateQueue`): load its queued weights (the queue's `load`, Linux's `cfs_rq->load`, the running and delayed threads included), runnable its runnable threads, util while one runs.
- **Read as of now** (`peltQueueAt`): an update of a copy. A queue changes only at its updates, so this is exact: an idle core's sleepers fade with no one touching it, unlike Linux's 32 ms kicks.
- **The decay** (`peltDecay`): a shift for each 32 periods, a 32-bit table product for the rest (a 128-bit product), 0 past 2016; the table and `LOAD_AVG_MAX` (47742) are Linux's, from its formula.
- **Cost:** an update is three decays when a period ended (a shift and a product each) and two more for the time between; else a few additions.

## Kept at each event

`sched/fair.c`, as Linux's `update_load_avg` and its callers. Each thread's `FairEntity` holds its average and util_est; each `FairQueue` its threads' averages summed, sleepers included as they fade (Linux: "the direct sum of all its entities (blocked and runnable) avg").

- **The rule that makes reading as of now exact:** before an event changes a queue's weights, runnable count or running thread, its average and the thread's are brought to now as things stood; after it, the average and the new inputs are published under a sequence count (`docs/architecture/locks.md`). A reader before the publish sees the last event's, still true up to now.
- **Events:** enqueue (a thread new or from another queue attached, its period lined up with the queue's, Linux's `attach_entity_load_avg`), dequeue (a thread leaving for another queue or exiting detached), the switch (`set_next_entity`, `put_prev_entity`), a delayed thread requeued. No update at the slice's end (Linux's `entity_tick`): one long step or many short ones give the same sums.
- **Running** means a queued thread runs; Linux counts its `h_curr`, which still names a thread just gone to sleep until the switch, and our pull before idling runs between the two.
- **A new thread** (Linux's `post_init_entity_util_avg`): load at its weight, util the queue's util per unit of load times its weight, at most half the core's unused capacity: 512, 256, 128 on an idle core. The queue is brought to now first; Linux reads it as last updated.
- **Woken onto another core** (`fairMoveAsleep`, Linux's `migrate_task_rq_fair`): the waker holds no lock of the old queue, so the thread's average, aged to that queue's last update as it stands in its sums, goes into the queue's removed sums (atomic, no lock: a torn read only takes a share off one event late), taken off at its next event. The thread is then aged to now exactly, where Linux guesses an idle core's missed time (`migrate_se_pelt_lag`).
- **util_est** (Linux's `util_est_update`, at each sleep, delayed or not): a rise taken whole, a drop a quarter of the way; skipped within 1%, when the thread waited more than it ran, or when its util has not changed since the last sample. A queue's is its runnable threads' summed.
- **Read without the lock** (`fairLoadAt`): the published average, the removed sums taken off, aged to now. A thread moved off an idle core is gone at once; Linux shows it there until a stats kick.
- **Cost:** a PELT update of the thread and of the queue at each enqueue, dequeue and switch, and a publish of 12 words; 64 bytes more a thread (an entity is 200), a reader a decay a sum. No timers and no kicks.

## Tests

`tests/pelt_test.c` checks against the definition worked out in floating point, unit by unit: random threads (asleep, waiting, running; weights 3, 1024, 88761) and a random queue, after each update ending a period, within 4 and 0.5% (Linux's series sits 0.1% under the real one). Also the table and `LOAD_AVG_MAX` worked out again, the decay's bounds and its end past 2016 periods, a thread always running at 1024, halving in 32 periods asleep, averages only at a period's end, time under a unit kept, time backwards, no load counting nothing, and a queue read as of now equal to an update of a copy and left unchanged.

`tests/fair_load_test.c`: random runs of six threads (sleeps, delays, wakes, preemptions, exits and new threads) where the queue's sums, read as of each moment, equal its threads' within two average units a thread (the sums, as averages are only worked out at a period's end); new threads' 512, 256, 128, 64; a pulled, a woken-elsewhere and an exited thread's share leaving its queue; a delayed thread load but not runnable; a read matching the queue's own next update; util_est's rules case by case. `wake_cores_test.c` checks a wake onto another core takes the load off the old one.
