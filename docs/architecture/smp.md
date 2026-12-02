# The other cores

Covers: `src/smp/`

How the kernel counts the cores and makes room for them. The research, Limine's way and Linux's, and the plan for the rest of the roadmap's step: `docs/research/SMP.md`. Per-core data: `docs/architecture/per-core.md`; locks: `docs/architecture/locks.md`.

## Limine's list

- **The MP request** (`src/boot/limine.c`) makes Limine wake every core and park it in its own memory. It asks for x2APIC: without it Limine skips every core whose APIC ID is past 0xfe. So Limine turns x2APIC on in each core, and the APIC's mode choice logs Linux's `x2apic: enabled by BIOS, switching to x2apic ops` (`docs/architecture/apic.md`).
- **The copy** (`src/boot/limine_copy.c`) keeps only `coreCount`, `coresX2apic` and where the boot core is on the list. The list stays in Limine's memory, read through `bootCoreAt` until that memory is reclaimed: its size has no roof but the machine's, so it is not copied.
- **Our numbers:** the boot core is 0, the others follow in Limine's order, as Linux numbers the boot CPU 0. `bootCoreAt(info, n, &core)` gives core `n`'s APIC ID and ACPI processor UID in one step.
- **Not trusted blindly:** no answer, an empty list or one without the boot core (`bsp_lapic_id`) leaves the boot core alone, and `coresRefusal` says why; the boot logs `smp: only the boot core: <why>`.

## How many

`smpCount` (`src/smp/cores.c`, pure) turns the loader's count and the settings into two numbers, as Linux's kernel/smp.c:

| Count | Linux's | Is |
|---|---|---|
| `possible` | `nr_cpu_ids` | The cores room is made for: the loader's count, at most `SMP_MOST_CORES` (8192, Linux's `NR_CPUS` under `CONFIG_MAXSMP`), lowered by `nr_cpus=` |
| `started` | `setup_max_cpus` | The cores run, the boot core included: at most `maxcpus=`; `nosmp` and `maxcpus=0` leave the boot core alone |

- **Settings, Linux's to the letter:** `nosmp` is `maxcpus=0`, the last word winning; `nr_cpus=` is taken only when above 0 and below the cores found. Where we differ: Linux's `nosmp` also turns the IOAPIC off on x86; ours keeps it: one core still takes its devices' interrupts through it, and Linux keeps its own `noapic` for turning it off.
- **Lines:** past the limit, `CPU topo: CPU limit of 2 reached. Ignoring further CPUs` (Linux's `pr_warn_once`); always setup_percpu's `setup_percpu: NR_CPUS:8192 nr_cpumask_bits:4 nr_cpu_ids:4 nr_node_ids:1` (Linux's masks are off-stack under `MAXSMP`, so the bits are `nr_cpu_ids`).
- **When:** `smpCountCores` right after the settings, before memory starts: the slab is sized before ACPI's tables are read, so the count comes from Limine. The MADT later lists the same cores (`CPU topo: Allowing 4 present CPUs plus 4 hotplug CPUs`).

## Room for each core

- **Arrays, not per-core data,** as other cores reach them (a lock's queue, a drain): the lock queue's nodes, the buddy's page caches and the slab's magazines, `possible` of each, from the early allocator before the buddy starts (`src/init/memory.c`). 768 bytes a core: 192, 320 and 256.
- **Cache-line aligned:** `struct BuddyCache` and `struct SlabMagazines` start on a 64-byte line, as `struct SpinNodes` does, so neighbouring cores never share one.
- **The slab's sizes** follow `possible`, as SLUB's follow `num_present_cpus` (`docs/architecture/slab.md`).
- **The loader's memory** stays unreclaimed while other cores are parked in it (`boot: loader memory: kept, 3 cores parked in it`), until the roadmap's next stage moves them out first.

## Tests

- `tests/smp_count_test.c`: the counts under each setting and the limit; `tests/boot_copy_test.c`: the list's copy, the boot core found anywhere on it, broken lists refused. Five planted bugs, each caught.
- `boot-test` expects the `setup_percpu` line; `boot-smp-test` (`--smp 4,maxcpus=8`) `nr_cpu_ids:4`; `boot-nr-cpus-test` (`--smp 4`, `nr_cpus=2`) the limit line and `nr_cpu_ids:2`.
