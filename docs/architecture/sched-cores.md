# Threads across cores

Covers: `src/sched/topology.c`, `src/sched/topology.h`, `tests/sched_topology_test.c`

How the scheduler spreads threads over the cores: which cores share what, and (as the scheduler's fifth stage is built, `ROADMAP.md`) placement on wake, the pull before idling, the kick to an idle core. One core's queue, sleeping and waking: `docs/architecture/sched.md`. The plan and its sources: `docs/research/SCHEDULER.md`.

## Which cores share what

Linux's sched domains at the two levels placement reads: a core's threads (SMT) and its last-level cache (Linux's `sd_llc`, the MC domain on x86).

- **Each core's cache ID** (Linux's `llc_id`) comes from its own CPUID as it arrives (`topologyCacheId`, `docs/architecture/smp.md`), kept by number in `src/smp/wake.c` (`smpCacheId`). Its own core is its APIC ID above the thread bits (`topologyUnit(TOPOLOGY_CORE)`), unique across packages.
- **Built once every core is up** (`schedStartCores`, Linux's `sched_init_smp`), on the boot core: `schedTopologyBuild` (pure) gives each online core a `struct SchedCache` (its ID and its cores, a bitmap of core numbers, Linux's `cpu_llc_shared_mask`) and its core's threads (Linux's `cpu_smt_mask`). One map a cache and one a core, shared by their members, so `schedSharesCache` (Linux's `cpus_share_cache`) compares two pointers. A core offline is in no map.
- **One allocation** holds the pointer tables and every map, so a refusal leaves nothing to free (the boot panics, as Linux's scheduler setup). Building is quadratic in the cores, as Linux's `set_cpu_sibling_map`: once, at boot. Memory: a map of possible bits a cache and a core, at most twice Linux's per-core masks.
- **Each queue's `cacheId`** is then set (atomically: a wake on another core may read it), which until then is 0 everywhere: the wake list's choice (`docs/architecture/sched.md`) reads it.
- **The log line,** ours: `sched: 4 CPUs online; cores: 2, last-level caches: 2`.

## Tests

- `tests/topology_test.c`: the cache ID on simulated Intel (leaf 4's L3, else its L2, else the package), AMD (Zen 2's 0x8000001D, Zen 1's core complex, pre-Zen's node, the die without TOPOEXT or an L3) and Hygon CPUs; eleven planted bugs caught.
- `tests/sched_topology_test.c`: siblings and caches of 4 cores of 2 threads in two caches, numbered primaries first; shared maps; a core offline, the first one included; one allocation, refused cleanly; maps past one word; six planted bugs caught.
- `boot-smp-test` (Skylake, 2 packages of one core's 2 threads): `sched: 4 CPUs online; cores: 2, last-level caches: 2`.
