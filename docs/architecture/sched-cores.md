# Threads across cores

Covers: `src/sched/topology.c`, `src/sched/topology.h`, `src/sched/place.c`, `src/sched/place.h`, `tests/sched_topology_test.c`, `tests/place_test.c`

How the scheduler spreads threads over the cores: which cores share what, where a woken thread goes, and (as the scheduler's fifth stage is built, `ROADMAP.md`) the pull before idling and the kick to an idle core. One core's queue, sleeping and waking: `docs/architecture/sched.md`. The plan and its sources: `docs/research/SCHEDULER.md`.

## Which cores share what

Linux's sched domains at the two levels placement reads: a core's threads (SMT) and its last-level cache (Linux's `sd_llc`, the MC domain on x86).

- **Each core's cache ID** (Linux's `llc_id`) comes from its own CPUID as it arrives (`topologyCacheId`, `docs/architecture/smp.md`), kept by number in `src/smp/wake.c` (`smpCacheId`). Its own core is its APIC ID above the thread bits (`topologyUnit(TOPOLOGY_CORE)`), unique across packages.
- **Built once every core is up** (`schedStartCores`, Linux's `sched_init_smp`), on the boot core: `schedTopologyBuild` (pure) gives each online core a `struct SchedCache` (its ID and its cores, a bitmap of core numbers, Linux's `cpu_llc_shared_mask`) and its core's threads (Linux's `cpu_smt_mask`). One map a cache and one a core, shared by their members, so `schedSharesCache` (Linux's `cpus_share_cache`) compares two pointers. A core offline is in no map.
- **One allocation** holds the pointer tables and every map, so a refusal leaves nothing to free (the boot panics, as Linux's scheduler setup). Building is quadratic in the cores, as Linux's `set_cpu_sibling_map`: once, at boot. Memory: a map of possible bits a cache and a core, at most twice Linux's per-core masks.
- **Each queue's `cacheId`** is then set (atomically: a wake on another core may read it), which until then is 0 everywhere: the wake list's choice (`docs/architecture/sched.md`) reads it.
- **The log line,** ours: `sched: 4 CPUs online; cores: 2, last-level caches: 2`.

## Placement on wake

Linux's `select_task_rq_fair` on a wake (`placeWake`, pure, in `sched/place.c`), called in `threadWakeUp` once the thread is off every queue and off its old core's stack, as Linux's `try_to_wake_up` calls `select_task_rq` then `set_task_cpu`. The thread's lag is kept relative to its queue's V, so it carries over to the new queue unchanged.

- **Who moves:** a thread made by `threadCreate`. One made by `threadCreateOn`, and each core's idle thread, is bound (`pinned`, Linux's `kthread_bind`), and so is every thread before the cores are known (`schedStartCores` publishes them to each queue with release).
- **The waker's core or the previous one** (`wake_affine`), unless the waker wakes many (`wake_wide`: one partner's flips at least the cache's size, the other's that many times more; flips count a wake of another thread than the last, halved once a second, `record_wakee`). An idle waker's core sharing the cache takes it unless the previous core is idle too; an idle previous core keeps it; else they are weighed (`wake_affine_weight`): the waker's load with the thread, times 100, against the previous one's times 100 plus half the domain's imbalance (110 between threads of a core, 117 above: 105 and 108).
- **Then an idle core near it** (`select_idle_sibling`): the target if idle; the previous core if idle under the target's cache; a bound waker alone on the previous core keeps its wakee there (Linux's per-CPU kthread rule, an I/O completion); the core used before the previous one (`recentCore`, Linux's `recent_used_cpu`); with SMT, an idle sibling of the previous core unless the cache is known to hold a wholly idle core; then the cache's cores from the one after the target, wrapping (`select_idle_cpu`), a wholly idle core first when one is known, else the first idle one; else the target.
- **Idle** is Linux's `idle_rq`: the idle thread running, nothing queued, nothing on the wake list. **Load** is the queue's `load`, Linux's `cfs_rq->load`: the queued weights, the running and delayed threads included, kept by `fair.c`, so no other core's thread is ever read through a pointer.
- **A wholly idle core** is flagged on its cache (`hasIdleCores`) as a core's last busy thread idles (`placeCoreIdle`, Linux's `update_idle_core`, from the switch to the idle thread) and cleared by a scan finding none. A core's threads met in a scan are skipped after (Linux's `cpumask_andnot`, here by comparing distances from the start): speed only.
- **Differs from Linux until its roadmap lines:** load is weights now, not PELT's averages, so the weighing does not take the thread's own load off its previous core (it is not there) and the scan is not bounded by the cache's use (`SIS_UTIL`); a new thread starts on its maker's core (Linux's fork places it on the idlest); no affinity masks; no clusters, asymmetric cores or SCHED_IDLE-only queues; no sync wakes.
- **Cost:** a wake reads the two cores' queues, then at most the cache's cores, each three relaxed loads; nothing is locked; the scan is skipped when the target, the previous or the recent core is idle.

## Tests

- `tests/topology_test.c`: the cache ID on simulated Intel (leaf 4's L3, else its L2, else the package), AMD (Zen 2's 0x8000001D, Zen 1's core complex, pre-Zen's node, the die without TOPOEXT or an L3) and Hygon CPUs; eleven planted bugs caught.
- `tests/sched_topology_test.c`: siblings and caches of 4 cores of 2 threads in two caches, numbered primaries first; shared maps; a core offline, the first one included; one allocation, refused cleanly; maps past one word; six planted bugs caught.
- `tests/place_test.c`: placement over queues whose state the tests set, each Linux step and its order (bound threads, idle and busy wakers, the weighing on nice 0 and -5, a wholly idle core before an idle sibling, the flag set and cleared, the recent core before the scan, wake_wide's both sides, the bound waker alone and not); 20 planted bugs caught, 3 left as Linux's that no result shows (named in `sched/place.c`).
- `tests/wake_cores_test.c`: a sleeper on busy core 1 woken from idle core 0 under one cache moves there and runs at once.
- `boot-smp-test` (Skylake, 2 packages of one core's 2 threads): `sched: 4 CPUs online; cores: 2, last-level caches: 2`. `boot-wake-test`: a thread free to move, asleep on busy CPU 3, woken from busy CPU 0, wakes on CPU 1 (without placement, on CPU 3).
