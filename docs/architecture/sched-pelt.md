# Load tracking

Covers: `src/sched/pelt.c`, `src/sched/pelt.h`, `tests/pelt_test.c`

How busy each thread and each core has been: Linux's PELT, its arithmetic followed, read as of now as Managarm's (the plan and its sources: `docs/research/PELT.md`). Built in stages (`ROADMAP.md`); the first, the arithmetic, is pure and not yet wired to the queues.

## The arithmetic

`sched/pelt.c`, Linux's `pelt.c` in our names: no clock, no locks; the caller passes the time.

- **The sums** (`struct PeltAverage`, Linux's `sched_avg`): time in units of 1024 ns, periods of 1024 units; a period's share counts y times the next newer one's, y^32 = 1/2. `lastUpdate` moves by whole units, so updates closer than a unit lose nothing.
- **An update** (`peltUpdate`, Linux's `___update_load_sum` then `___update_load_avg`) adds the time since the last one as spent with the load, runnable count and running flag unchanged, then recomputes the averages if a period ended; nothing counts while load is 0. Time going backwards only moves `lastUpdate`.
- **A thread** (`peltUpdateThread`): load and runnable 1 while queued, util while running, its load average times its weight. **A queue** (`peltUpdateQueue`): load its queued weights, runnable its runnable threads, util while one runs.
- **Read as of now** (`peltQueueAt`): an update of a copy. A queue changes only at its updates, so this is exact: an idle core's sleepers fade with no one touching it, unlike Linux's 32 ms kicks.
- **The decay** (`peltDecay`): a shift for each 32 periods, a 32-bit table product for the rest (a 128-bit product), 0 past 2016; the table and `LOAD_AVG_MAX` (47742) are Linux's, from its formula.
- **Cost:** an update is three decays when a period ended (a shift and a product each) and two more for the time between; else a few additions.

## Tests

`tests/pelt_test.c` checks against the definition worked out in floating point, unit by unit: random threads (asleep, waiting, running; weights 3, 1024, 88761) and a random queue, after each update ending a period, within 4 and 0.5% (Linux's series sits 0.1% under the real one). Also the table and `LOAD_AVG_MAX` worked out again, the decay's bounds and its end past 2016 periods, a thread always running at 1024, halving in 32 periods asleep, averages only at a period's end, time under a unit kept, time backwards, no load counting nothing, and a queue read as of now equal to an update of a copy and left unchanged. 20 planted bugs caught.
