# The other cores

Covers: `src/smp/`, `src/arch/trampoline.c`, `src/arch/trampoline.h`, `src/arch/trampoline_climb.S`

How the kernel counts the cores from the MADT, makes room for them and wakes them through its own trampoline. The research: `docs/research/SMP.md` (Linux's way, the plan) and `docs/research/TRAMPOLINE.md` (the trampoline). Per-core data: `docs/architecture/per-core.md`; locks: `docs/architecture/locks.md`.

## The MADT's list

- **No MP request** (`src/boot/limine.c`): Limine then never touches the other cores ("This will not be done if this request is not present"); they stay where firmware left them until the kernel wakes them (the user's go, Dec 3, 2026, over Limine's start: `docs/research/TRAMPOLINE.md`). Our APIC code turns x2APIC on itself, Linux's `x2apic enabled` (`docs/architecture/apic.md`).
- **The cores** are the MADT's enabled entries (`src/acpi/madt.c`, Linux's rules: no invalid IDs, each APIC ID once, x2APIC entries below 0xff ignored beside local APIC ones). Disabled ones (hotplug, or Online Capable) are counted for Linux's line but not woken.
- **Our numbers:** the boot core is 0, the others follow in the MADT's order, as Linux numbers them. Without a MADT, the boot core alone: `smp: only the boot core: no MADT`.

## How many

`smpCount` (`src/smp/cores.c`, pure) turns the MADT's count and the settings into two numbers, as Linux's kernel/smp.c:

| Count | Linux's | Is |
|---|---|---|
| `possible` | `nr_cpu_ids` | The cores room is made for: the MADT's enabled count, at most `SMP_MOST_CORES` (8192, Linux's `NR_CPUS` under `CONFIG_MAXSMP`), lowered by `nr_cpus=` |
| `started` | `setup_max_cpus` | The cores run, the boot core included: at most `maxcpus=`; `nosmp` and `maxcpus=0` leave the boot core alone |

- **Settings, Linux's to the letter:** `nosmp` is `maxcpus=0`, the last word winning; `nr_cpus=` is taken only when above 0 and below the cores found; `cpu_init_udelay=` sets the wait after INIT in µs (`smpInitDelayUs`: unset, it is 0 on Intel from family 6, AMD from 0xf, Hygon from 0x18, else the MP spec's 10 ms, as Linux's `smp_set_init_udelay`); `nonmi_ipi` sends no NMIs when stopping the cores. Where we differ: Linux's `nosmp` also turns the IOAPIC off on x86; ours keeps it: one core still takes its devices' interrupts through it, and Linux keeps its own `noapic` for turning it off.
- **Lines:** past the limit, `CPU topo: CPU limit of 2 reached. Ignoring further CPUs` (Linux's `pr_warn_once`); always setup_percpu's `setup_percpu: NR_CPUS:8192 nr_cpumask_bits:4 nr_cpu_ids:4 nr_node_ids:1` (Linux's masks are off-stack under `MAXSMP`, so the bits are `nr_cpu_ids`).
- **When:** `smpCountCores` counts as soon as ACPI's tables are read, before the buddy (`docs/architecture/acpi.md`), and the per-core room below is sized by it.

## Room for each core

- **Arrays, not per-core data,** as other cores reach them (a lock's queue, a drain): the lock queue's nodes, the buddy's page caches and the slab's magazines, `possible` of each, from the early allocator before the buddy starts (`src/init/memory.c`). 768 bytes a core: 192, 320 and 256.
- **Cache-line aligned:** `struct BuddyCache` and `struct SlabMagazines` start on a 64-byte line, as `struct SpinNodes` does, so neighbouring cores never share one.
- **The slab's sizes** follow `possible`, as SLUB's follow `num_present_cpus` (`docs/architecture/slab.md`).

## Woken

`smpWakeCores` (`src/smp/wake.c`) runs once the clock (the waits' timeouts) and the boot core's APIC (the IPIs) run, before the loader's memory goes to the buddy: firmware may park cores in memory it calls usable. Each core arrives in a waiting room, as Linux's two steps, arrive then wait in a `cpu_relax` loop for go (`cpuhp_ap_sync_alive`; the user's choice of an early waiting room, Dec 2, 2026).

- **A start each** (`struct SmpCoreStart`, `src/smp/start.h`), from `kmalloc`. A core to start (number below `started`) also gets its per-core copy (whole pages from `kmalloc`), its GDT and TSS in that copy (`coreTables`, as Linux's `gdt_page` and `cpu_tss_rw`), its four IST stacks (`exceptionsMakeStacks`) and a 16 KiB kernel stack (`KERNEL_STACK_SIZE`, Linux's `THREAD_SIZE`), both from vmalloc above guard pages. Without room, or with an APIC ID of 0xff or more while the boot core is in xAPIC mode (Linux's `CPU 4 has invalid APIC ID 100. Aborting bringup`), it stays asleep.
- **The wake:** the trampoline armed once with the list of cores to start (`kernelTrampolineArm`), then each sent Linux's INIT and two STARTUP IPIs (`apicWakeCore`, `docs/architecture/apic.md`); primary threads first (`topologyIsPrimaryThread`, the APIC ID's thread bits 0), waited for, then their siblings, as Linux's parallel bring-up, so no sibling runs while its core's first thread could load microcode. Each kind waits Linux's 10 s (`smpWaitForStep`, pure; `cpuhp_wait_for_sync_state`). A failed send logs Linux's `do_boot_cpu failed(-5) to wakeup CPU#2`; a core never arriving, `CPU2 failed to report alive state`.
- **On arrival** (`trampolineArrive`, called by the climb on the core's own stack): the kernel's CR3, as Linux's `secondary_startup_64` loads `init_top_pgt` first; then `coreArrive`: write protection and the boot core's CR4 protections (global pages, SMEP, SMAP, UMIP, PCID; `memoryProtections`), its GDT and TSS, GS (`perCoreUse`), the one interrupt table, its stacks watched for guard hits, its `syscall` MSRs (`syscalls.md`), the boot core's MTRRs copied (`docs/architecture/paging.md`). It stores the number its GS gives, sets its step to arrived, then spins until `go`. A core that reached another's per-core copy panics.
- **Left asleep:** cores past `maxcpus`, past `nr_cpus` (never numbered, as Linux's) or without room are sent INIT (`apicSendInit`, Linux's `send_init_sequence`): the wait-for-SIPI state Linux leaves a core it never wakes, out of firmware's memory. Seen in QEMU's monitor (`info registers -a`): `CS=f000`, `EIP=fff0`, halted.
- **The line:** `smp: 3 cores woken through the trampoline in 1228 us, each through its own GS; 0 left asleep` in QEMU's software CPU with 4 cores, from the first INIT to the last arrival; then `boot: loader memory: 50504 KiB reclaimed` (`memoryReclaimLoader`), which no core runs in.

## Topology

Which cores share a core (threads), a die or a package, as Linux's `arch/x86/kernel/cpu/topology*.c` (`src/smp/topology.c`, pure; the research: `docs/research/SMP.md`).

- **Shifts, not a table:** each level owns a field of the APIC ID; `struct Topology` holds Linux's `dom_shifts`, the bits below each level's parent, for thread, core, module, tile, die, die group and package. Any core's package is `topologyUnit(&t, TOPOLOGY_PACKAGE, apicId)`, one shift: nothing is stored a core.
- **From the boot core's CPUID** (`topologyRead`), by vendor as Linux's `parse_topology`: Intel's leaf 0x1f, else 0xb, else CPUID 1's logical count (with HTT) over CPUID 4's cores; AMD's and Hygon's 0x1f, 0x80000026 (its CCD as Linux's tile, its socket as the die), 0xb, else 0x80000008's core bits, then 0x8000001e's threads a core on family 0x17 and later; other vendors the counts. CPUID comes through a callback, so the tests give simulated CPUs.
- **The last-level cache** (`topologyCacheId`, Linux's `llc_id`), from each core's own CPUID as it arrives (`smpCacheId`): Intel's by leaf 4, the L3 else the L2, the APIC ID with the sharing threads' bits cleared; without leaf 4 the package. AMD's and Hygon's with TOPOEXT and an L3: before Zen the node (0x8000001e), Zen 1 and Hygon the core complex (APIC ID bit 3 up), later the APIC ID above 0x8000001D's last leaf's sharing threads; else the die (Linux's `legacy_set_llc`). Family 0x10's node MSR is not read. The scheduler's use: `docs/architecture/sched-cores.md`.
- **Linux's checks and lines:** an unknown level type is the next level up (`Topology: leaf 0xb:2 Unknown domain type 5`); a thread level of shift 0 with CPUs is fixed; a subleaf naming another APIC ID is `[Firmware Bug]: CPUID leaf 0x1f subleaf 1 APIC ID mismatch 3 != 2`. Each started core reads its own CPUID before its systems and compares (`[Firmware Bug]: CPU3: Topology domain 1 shift 4 != 6`).
- **Logged** before the wake, over the MADT's enabled cores: `CPU topo: Max. logical packages:   1`, dies, dies a package, threads a core, the first package's cores and threads, in Linux's widths. Linux's node lines are left out: one node until NUMA.

## Started

`smpStartCores` runs once the boot core's APIC, timers and banks' poll run, logging Linux's `smp: Bringing up secondary CPUs ...` first:

- **Go,** then each core runs its systems (`startCoreSystems` in `src/init/main.c`, as Linux's `start_secondary`): its NMI state, its banks (`mceStartThisCore`: the #MC's handler is the boot core's, sealed), its APIC in the boot core's mode with both pins masked (`apicStartCore`), its irq work, its timer at the boot core's rate (`timerStartCore`), its banks' poll; last, it takes device lines (`irqLinesCoreOnline`, `docs/architecture/apic.md`). Its random generator is keyed from the base on its first draw (`docs/architecture/random.md`). Before its systems it compares its topology with the boot core's. Each logs its banks, `mce: CPU 3: 10 banks, polled every 300 s`. It then idles in a loop that, before each halt, runs the scheduler's idle work given in the start's setup (`schedIdle`, a layer above: a kicked balance, `docs/architecture/sched-balance.md`) and the TSC check below.
- **Online,** then idle: halted with interrupts on, no timer armed but the banks' 5-minute poll (Linux's too); only a due event or an interrupt sent to it wakes it.
- **The boot core waits** Linux's 10 s for each to come online (`CPU#2 (APIC ID 0x2) never came online` otherwise), then logs Linux's lines (`smpLogBroughtUp`): `smpboot: x86: Booting SMP configuration:`, `.... node  #0, CPUs:      #1 #2 #3` (`announce_cpu`'s columns, one wider than the possible cores' digits), `smp: Brought up 1 node, 4 CPUs`. Linux continues the CPUs' line to its record's end; ours wraps past 100 columns, under the first line's numbers. Linux's `Total of 4 processors activated (... BogoMIPS)` is not logged: there is no delay loop to measure.
- **The TLB:** a core coming online flushes its whole TLB right after setting its online bit, so a flush across cores that missed it is covered (`docs/architecture/vmalloc.md`, "The TLB flush").

## The TSC across cores

Linux's check that every core's TSC agrees with the boot core's (`src/smp/tsc_sync.c`, pure; the kernel's side in `wake.c`; the research: `docs/research/SMP.md`). It runs before go, while each core waits: the boot core gives it orders through its start (`orderKind`, `order`, `answered`): run a half of a warp test, or write its TSC_ADJUST.

- **Who runs a test** (`tscSyncChoose`, Linux's choices): with TSC_ADJUST, a core whose package already has a core passed (the boot core's package from the start) takes that core's value and runs nothing; `[Firmware Bug]: TSC ADJUST differs within socket(s), fixing all errors` once when its own differed. Without TSC_ADJUST every core runs: 2 ms beside a core of its package already running, 20 ms in a package of its own. `tsc=reliable` runs none, nor a clock on the HPET or PM timer, whose TSCs time nothing (`docs/architecture/time.md`); `test-tsc-sync` runs them anyway on the TSC clock, for QEMU.
- **A run** (`tscWarpRun`, Linux's `check_tsc_warp`): both cores meet, then read the TSC in turns under one lock for the run's length (or 10,000,000 reads); a read lower than the other core's last is a warp; warps seen by both cores in turn are random.
- **The verdict** (`tscSyncJudge`): no warp passes (`TSC synchronization [CPU#0 -> CPU#2]: passed`, at debug). With a warp and a try left, the new core moves its TSC_ADJUST by its own warp (it was behind) or minus the boot core's (it was ahead), `TSC ADJUST compensate: CPU2 observed 4210 warp. Adjust: 4210`, and runs again: 3 tries with TSC_ADJUST, 1 without.
- **A warp left parks the core** (the user's choice, Dec 3, 2026): `TSC synchronization [CPU#0 -> CPU#2]:`, `Measured 4999914 cycles TSC warp between CPUs; CPU#2 left parked` (Linux's says `turning off TSC clock.`), and `TSC warped randomly between CPUs` when so. It gets INIT, as a core left asleep. A later core of its package, with no passed core to copy, runs its own test.
- **Kept right** (`tscAdjustVerify`, Linux's `tsc_verify_tsc_adjust`): each core, before it halts, at most once a second, reads its TSC_ADJUST and puts it back if firmware moved it, `[Firmware Bug]: TSC ADJUST differs: CPU2 -7 --> 40. Restoring` the first time. Linux's 10-minute timer visiting each core is left out while every core idles: it comes with the scheduler, when a busy core may not.
- **In QEMU:** its software CPU has no TSC_ADJUST, so only the runs are seen there: about 2 ms for CPU#1 and CPU#3, 20 ms for CPU#2, the first of the second package.

## Our trampoline

The page every core climbs from, at boot and later for cores back online and after sleep (`docs/research/TRAMPOLINE.md`):

- **Two pages below 1 MiB** (`trampolinePickPages`, `src/smp/trampoline.c`): the highest two touching usable pages, as Linux's memblock takes from the top, never page 0. The code page is the one the STARTUP IPI names, its vector the page's number; the data page follows it. The buddy never hands out the first 1 MiB, so they stay the trampoline's.
- **Its page table** (`trampolineBuildTable`): a top table below 4 GiB, from the buddy's low pool, as the climb loads CR3 in 32-bit mode; low half only those two pages 1:1, the code read and executed, the data read alone, neither global. `trampolineCopyKernelHalf` copies the kernel's half in before each wake.
- **The climb** (`src/arch/trampoline_climb.S`, 205 bytes, no relocations), as Linux's trampoline_64.S: in real mode `cli`, `wbinvd`, DS from CS, the code page's address into EBX, an empty IDT (a fault shuts the core down), Linux's GDT (`0x08` 32-bit code, `0x10` 64-bit code, `0x18` data), CR0's PE, a far jump; in 32-bit mode the segments, Linux's PAT, the boot core's CR4 (PCIDE off), the trampoline's CR3, the boot core's EFER (LMA off), CR0 with paging (Linux's `CR0_STATE`), a far jump; in 64-bit mode its APIC ID from CPUID (leaf 0xb's x2APIC ID, else leaf 1's top byte; Linux reads the APIC instead), searched for in the kernel's list of `{APIC ID, stack top, argument}`, then `entry(argument)` on that stack, still on the trampoline's table. Not on the list: `cli; hlt` for good, as Linux's. No stack before its own, so no lock: every core climbs at once.
- **Its data page** (`trampolineFillData`, `src/arch/trampoline.c`, pure): everything that depends on an address, so the code is copied as is: the jumps' targets, the GDT's base, CR3, CR4, EFER, PAT, the list, the entry, the CPUID leaf. `kernelTrampolineArm` fills it from the boot core's registers and copies the kernel's half in before each wake.
- **At boot** (`src/smp/kernel_trampoline.c`, before the wake): the code page filled with `int3` (OpenBSD's choice) past the climb, copied in, and its direct-map alias made read-only (`memoryWriteProtect`; below 640 KiB the direct map is in 4 KiB pages, as the VGA hole ends RAM's run there); `smp: trampoline: code at 0x9e000 (STARTUP vector 0x9e), data at 0x9f000, page table at 0xd5bb000` in QEMU. Without two pages, Linux's `No memory below 1 MiB for the real-mode trampoline`, and no core is woken.

## Stopped

A panic stops every other core before it writes a line, any core can ask every core for its NMI backtrace, and any can run a function on the others and wait (Linux's call-function interrupt); all three are readied by `smpStartCores` before it lets a core go (`smpStopStart`, `smpBacktraceStart`, `smpCallStart`): `docs/architecture/stop.md`.

## Tests

- `tests/apic_wake_test.c`: Linux's wake event by event (writes, IPIs, waits) on a modern and an old CPU, the ESR with few LVTs, an error from a STARTUP stopping it, one from the INIT not blamed on the STARTUP, a busy ICR given up after 100 ms; `tests/smp_count_test.c`: the INIT delay by vendor and family, and the setting; twenty-three planted bugs caught.
- `tests/trampoline_data_test.c`: the climb fits a page and starts with `cli; wbinvd`; the jumps land at the code page's labels through Linux's selectors; Linux's GDT, its register, the empty IDT; CR4, EFER masked, PAT, CR3, the list and entry passed on; the CPUID leaf; eighteen planted bugs caught. The bytes were checked by disassembling each mode.
- `tests/trampoline_test.c`: the pages' choice (the highest, cut at 1 MiB and to whole pages, usable only, never page 0, two touching or none); the table's two pages and their rights, nothing else, a top table above 4 GiB refused, running out of tables, the kernel's half copied; fourteen planted bugs caught.
- `tests/tsc_sync_test.c`: both halves of a run on Windows threads reading one counter, a planted offset making the new core behind, ahead, or both in turn; the verdicts and their moves, the last try; who runs or copies, with and without TSC_ADJUST and with `tsc=reliable`; the idle check; ten planted bugs caught.
- `tests/topology_test.c`: each leaf's shifts on Intel, AMD and another vendor, the order leaves are tried, the counts' rounding, the fix-up and firmware-bug lines, a core compared, primary threads, Linux's lines; fifteen planted bugs caught. Its cache IDs: `docs/architecture/sched-cores.md`.
- `tests/smp_count_test.c`: the counts under each setting and the limit; `tests/smp_arrival_test.c`: the wait on a fake clock, a core reaching its step during it, one given up after the timeout; `tests/smp_lines_test.c`: Linux's bring-up lines and their widths, the wrap, the boot core alone; `tests/apic_test.c`: INIT asserted, then deasserted.
- `boot-test`: `x2apic enabled`, the `setup_percpu` line and `Brought up 1 node, 1 CPU`. `boot-smp-test` (`--smp 4,maxcpus=8`, two packages of two threads, so both kinds are woken): `nr_cpu_ids:4`, the trampoline's line, 3 woken and 0 asleep, the loader's memory reclaimed, each core's banks, the bring-up lines, no wake error. `boot-xapic-test` (`--smp 2`, `nox2apic`): the second core woken through the xAPIC page's ICR. `boot-nr-cpus-test` (`--smp 4`, `nr_cpus=2`): the limit line, `nr_cpu_ids:2`, 1 woken, 2 CPUs up. `boot-nosmp-test` (`--smp 2`, `nosmp`): `nr_cpu_ids:2`, 0 woken, 1 asleep, 1 CPU.
- Seen failing, planted: the climb loading CR4's field as CR3 and the kernel's half never copied (the core faults with an empty IDT: QEMU closes); the climb reading the APIC ID from the wrong register (no core finds itself: the boot outlasts the runner's limit); the siblings never woken (`boot-smp-test` misses CPUs 1 and 3). Before: GS never pointed at the core's copy (its first per-core write faulted on the template); a core's APIC never started (its timer panicked). INIT's effect on a core left asleep is seen only by the look above: the runner keeps no monitor answers.
