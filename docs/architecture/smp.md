# The other cores

Covers: `src/smp/`, `src/arch/trampoline.c`, `src/arch/trampoline.h`, `src/arch/trampoline_climb.S`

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

- **Settings, Linux's to the letter:** `nosmp` is `maxcpus=0`, the last word winning; `nr_cpus=` is taken only when above 0 and below the cores found; `cpu_init_udelay=` sets the wait after INIT in µs (`smpInitDelayUs`: unset, it is 0 on Intel from family 6, AMD from 0xf, Hygon from 0x18, else the MP spec's 10 ms, as Linux's `smp_set_init_udelay`). Where we differ: Linux's `nosmp` also turns the IOAPIC off on x86; ours keeps it: one core still takes its devices' interrupts through it, and Linux keeps its own `noapic` for turning it off.
- **Lines:** past the limit, `CPU topo: CPU limit of 2 reached. Ignoring further CPUs` (Linux's `pr_warn_once`); always setup_percpu's `setup_percpu: NR_CPUS:8192 nr_cpumask_bits:4 nr_cpu_ids:4 nr_node_ids:1` (Linux's masks are off-stack under `MAXSMP`, so the bits are `nr_cpu_ids`).
- **When:** `smpCountCores` right after the settings, before memory starts: the slab is sized before ACPI's tables are read, so the count comes from Limine. The MADT later lists the same cores (`CPU topo: Allowing 4 present CPUs plus 4 hotplug CPUs`).

## Room for each core

- **Arrays, not per-core data,** as other cores reach them (a lock's queue, a drain): the lock queue's nodes, the buddy's page caches and the slab's magazines, `possible` of each, from the early allocator before the buddy starts (`src/init/memory.c`). 768 bytes a core: 192, 320 and 256.
- **Cache-line aligned:** `struct BuddyCache` and `struct SlabMagazines` start on a 64-byte line, as `struct SpinNodes` does, so neighbouring cores never share one.
- **The slab's sizes** follow `possible`, as SLUB's follow `num_present_cpus` (`docs/architecture/slab.md`).
## Off the loader's memory

Limine parks each core in its own memory: its code, stack, GDT and page tables. `smpReleaseCores` (`src/smp/release.c`) moves every core out before that memory goes to the buddy, once the clock runs, as the wait has a timeout (the user's choice of an early release into a waiting room, Dec 2, 2026; `docs/research/SMP.md`).

- **A start each** (`struct SmpCoreStart`, `src/smp/start.h`), from `kmalloc`. A core to start (number below `started`) also gets its per-core copy (whole pages from `kmalloc`), its GDT and TSS in that copy (`coreTables`, as Linux's `gdt_page` and `cpu_tss_rw`), its four IST stacks (`exceptionsMakeStacks`) and a 16 KiB kernel stack (`KERNEL_STACK_SIZE`, Linux's `THREAD_SIZE`), both from vmalloc above guard pages. Without room, it is parked instead.
- **The release** (`bootReleaseCore`): the start's address in Limine's `extra_argument`, then `goto_address` by a release store, as the protocol says. All cores run at once.
- **On Limine's stack and tables,** `coreEntry` turns on no-execute and Linux's PAT, which the kernel's tables use. The start lies in the kernel's direct map, which Limine's tables lack, so it is read only after `cpuEnterTables`: one piece of assembly loads the kernel's tables, then the stack top from the start, touching no stack in between.
- **A parked core** (`maxcpus=`, `nr_cpus=`, `nosmp`, or no room) has a top of 0: it sets its step to arrived and spins with interrupts off on no stack, never again touching the loader's memory, until INIT (below).
- **A core to start,** `coreArrive` on its own stack: write protection and the boot core's CR4 protections (global pages, SMEP, SMAP, UMIP; `memoryProtections`), its GDT and TSS, GS (`perCoreUse`), the one interrupt table, its stacks watched for guard hits. It stores the number its GS gives, sets its step to arrived, then spins until `go`, as Linux's cores wait in `cpuhp_ap_sync_alive`.
- **The wait** (`smpWaitForStep`, pure): Linux's 10 s (`cpuhp_wait_for_sync_state`). A core that reached another's per-core copy panics. One that never arrives is logged, `smp: CPU#2 (APIC ID 0x2) never left the loader's memory`, and the loader's memory is kept (`boot: loader memory: kept, 2 cores still run in it`).
- **The line:** how many moved, to start and parked (the wording: `docs/architecture/boot-tests.md`), 3.6 ms after the clock in QEMU with 4 cores; then `boot: loader memory: 50696 KiB reclaimed` (`memoryReclaimLoader`).
- **The MADT's check:** the MADT's enabled cores and the loader's, by APIC ID, both sorted (`lib/sort.h`, Linux's heapsort) and walked together (`smpCompareCores`); each on one list only is a warning, `smp: APIC ID 0x6 is in the MADT, but the loader did not start it`, or `... was started by the loader, but is not in the MADT`. Cores the MADT lists disabled (hotplug, or Online Capable, which Limine ignores) are not compared.

## Topology

Which cores share a core (threads), a die or a package, as Linux's `arch/x86/kernel/cpu/topology*.c` (`src/smp/topology.c`, pure; the research: `docs/research/SMP.md`).

- **Shifts, not a table:** each level owns a field of the APIC ID; `struct Topology` holds Linux's `dom_shifts`, the bits below each level's parent, for thread, core, module, tile, die, die group and package. Any core's package is `topologyUnit(&t, TOPOLOGY_PACKAGE, apicId)`, one shift: nothing is stored a core.
- **From the boot core's CPUID** (`topologyRead`), by vendor as Linux's `parse_topology`: Intel's leaf 0x1f, else 0xb, else CPUID 1's logical count (with HTT) over CPUID 4's cores; AMD's and Hygon's 0x1f, 0x80000026 (its CCD as Linux's tile, its socket as the die), 0xb, else 0x80000008's core bits, then 0x8000001e's threads a core on family 0x17 and later; other vendors the counts. CPUID comes through a callback, so the tests give simulated CPUs.
- **Linux's checks and lines:** an unknown level type is the next level up (`Topology: leaf 0xb:2 Unknown domain type 5`); a thread level of shift 0 with CPUs is fixed; a subleaf naming another APIC ID is `[Firmware Bug]: CPUID leaf 0x1f subleaf 1 APIC ID mismatch 3 != 2`. Each started core reads its own CPUID before its systems and compares (`[Firmware Bug]: CPU3: Topology domain 1 shift 4 != 6`).
- **Logged** once the cores have arrived, over the MADT's enabled cores (else the loader's): `CPU topo: Max. logical packages:   1`, dies, dies a package, threads a core, the first package's cores and threads, in Linux's widths. Linux's node lines are left out: one node until NUMA.

## Started

`smpStartCores` runs once the boot core's APIC, timers and banks' poll run, logging Linux's `smp: Bringing up secondary CPUs ...` first:

- **A parked core is sent INIT** (`apicSendInit`, Linux's `send_init_sequence`): it stops spinning and waits for a STARTUP IPI at the reset vector, as a core Linux never woke; our own trampoline can start it later. Seen in QEMU's monitor (`info registers -a`): `CS=f000`, `EIP=fff0`, halted.
- **Go,** then each core runs its systems (`startCoreSystems` in `src/init/main.c`, as Linux's `start_secondary`): its NMI state, its generator from its own RDSEED and RDRAND, its banks (`mceStartThisCore`: the #MC's handler is the boot core's, sealed), its APIC in the boot core's mode with both pins masked (`apicStartCore`), its irq work, its timer at the boot core's rate (`timerStartCore`), its banks' poll; last, it takes device lines (`irqLinesCoreOnline`, `docs/architecture/apic.md`). Before its systems it compares its topology with the boot core's. Each logs its banks, `mce: CPU 3: 10 banks, polled every 300 s`.
- **Online,** then idle: halted with interrupts on, no timer armed but the banks' 5-minute poll (Linux's too); only a due event or an interrupt sent to it wakes it.
- **The boot core waits** Linux's 10 s for each to come online (`CPU#2 (APIC ID 0x2) never came online` otherwise), then logs Linux's lines (`smpLogBroughtUp`): `smpboot: x86: Booting SMP configuration:`, `.... node  #0, CPUs:      #1 #2 #3` (`announce_cpu`'s columns, one wider than the possible cores' digits), `smp: Brought up 1 node, 4 CPUs`. Linux continues the CPUs' line to its record's end; ours wraps past 100 columns, under the first line's numbers. Linux's `Total of 4 processors activated (... BogoMIPS)` is not logged: there is no delay loop to measure.
- **In QEMU,** 3 cores are online within 4 ms of go.
- **Not yet:** only the boot core changes mappings; the others never touch what it unmaps until the roadmap's TLB shootdowns. A panic does not yet stop the other cores (the roadmap's NMI step).

## The TSC across cores

Linux's check that every core's TSC agrees with the boot core's (`src/smp/tsc_sync.c`, pure; the kernel's side in `release.c`; the research: `docs/research/SMP.md`). It runs before go, while each core waits: the boot core gives it orders through its start (`orderKind`, `order`, `answered`): run a half of a warp test, or write its TSC_ADJUST.

- **Who runs a test** (`tscSyncChoose`, Linux's choices): with TSC_ADJUST, a core whose package already has a core passed (the boot core's package from the start) takes that core's value and runs nothing; `[Firmware Bug]: TSC ADJUST differs within socket(s), fixing all errors` once when its own differed. Without TSC_ADJUST every core runs: 2 ms beside a core of its package already running, 20 ms in a package of its own. `tsc=reliable` runs none, nor a clock on the HPET or PM timer, whose TSCs time nothing (`docs/architecture/time.md`); `test-tsc-sync` runs them anyway on the TSC clock, for QEMU.
- **A run** (`tscWarpRun`, Linux's `check_tsc_warp`): both cores meet, then read the TSC in turns under one lock for the run's length (or 10,000,000 reads); a read lower than the other core's last is a warp; warps seen by both cores in turn are random.
- **The verdict** (`tscSyncJudge`): no warp passes (`TSC synchronization [CPU#0 -> CPU#2]: passed`, at debug). With a warp and a try left, the new core moves its TSC_ADJUST by its own warp (it was behind) or minus the boot core's (it was ahead), `TSC ADJUST compensate: CPU2 observed 4210 warp. Adjust: 4210`, and runs again: 3 tries with TSC_ADJUST, 1 without.
- **A warp left parks the core** (the user's choice, Dec 3, 2026): `TSC synchronization [CPU#0 -> CPU#2]:`, `Measured 4999914 cycles TSC warp between CPUs; CPU#2 left parked` (Linux's says `turning off TSC clock.`), and `TSC warped randomly between CPUs` when so. It gets INIT, as a parked core. A later core of its package, with no passed core to copy, runs its own test.
- **Kept right** (`tscAdjustVerify`, Linux's `tsc_verify_tsc_adjust`): each core, before it halts, at most once a second, reads its TSC_ADJUST and puts it back if firmware moved it, `[Firmware Bug]: TSC ADJUST differs: CPU2 -7 --> 40. Restoring` the first time. Linux's 10-minute timer visiting each core is left out while every core idles: it comes with the scheduler, when a busy core may not.
- **In QEMU:** its software CPU has no TSC_ADJUST, so only the runs are seen there: about 2 ms for CPU#1 and CPU#3, 20 ms for CPU#2, the first of the second package. With a warp of 5,000,000 cycles planted in CPU#2's reads, it was parked and CPU#3 ran its own 20 ms and passed; 3 CPUs came up.

## Our trampoline

Being built, to replace Limine's start of the cores (`docs/research/TRAMPOLINE.md`, the roadmap's stages). So far its memory and its climb:

- **Two pages below 1 MiB** (`trampolinePickPages`, `src/smp/trampoline.c`): the highest two touching usable pages, as Linux's memblock takes from the top, never page 0. The code page is the one the STARTUP IPI names, its vector the page's number; the data page follows it. The buddy never hands out the first 1 MiB, so they stay the trampoline's.
- **Its page table** (`trampolineBuildTable`): a top table below 4 GiB, from the buddy's low pool, as the climb loads CR3 in 32-bit mode; low half only those two pages 1:1, the code read and executed, the data read alone, neither global. `trampolineCopyKernelHalf` copies the kernel's half in before each wake.
- **The climb** (`src/arch/trampoline_climb.S`, 205 bytes, no relocations), as Linux's trampoline_64.S: in real mode `cli`, `wbinvd`, DS from CS, the code page's address into EBX, an empty IDT (a fault shuts the core down), Linux's GDT (`0x08` 32-bit code, `0x10` 64-bit code, `0x18` data), CR0's PE, a far jump; in 32-bit mode the segments, Linux's PAT, the boot core's CR4 (PCIDE off), the trampoline's CR3, the boot core's EFER (LMA off), CR0 with paging (Linux's `CR0_STATE`), a far jump; in 64-bit mode its APIC ID from CPUID (leaf 0xb's x2APIC ID, else leaf 1's top byte; Linux reads the APIC instead), searched for in the kernel's list of `{APIC ID, stack top, argument}`, then `entry(argument)` on that stack, still on the trampoline's table. Not on the list: `cli; hlt` for good, as Linux's. No stack before its own, so no lock: every core climbs at once.
- **Its data page** (`trampolineFillData`, `src/arch/trampoline.c`, pure): everything that depends on an address, so the code is copied as is: the jumps' targets, the GDT's base, CR3, CR4, EFER, PAT, the list, the entry, the CPUID leaf. `kernelTrampolineArm` fills it from the boot core's registers and copies the kernel's half in before each wake.
- **At boot** (`src/smp/kernel_trampoline.c`, before the cores are released): the code page filled with `int3` (OpenBSD's choice) past the climb, copied in, and its direct-map alias made read-only (`memoryWriteProtect`; below 640 KiB the direct map is in 4 KiB pages, as the VGA hole ends RAM's run there); `smp: trampoline: code at 0x9e000 (STARTUP vector 0x9e), data at 0x9f000, page table at 0xd5bb000` in QEMU. Without two pages, Linux's `No memory below 1 MiB for the real-mode trampoline`.

## Tests

- `tests/apic_wake_test.c`: Linux's wake event by event (writes, IPIs, waits) on a modern and an old CPU, the ESR with few LVTs, an error from a STARTUP stopping it, one from the INIT not blamed on the STARTUP, a busy ICR given up after 100 ms; `tests/smp_count_test.c`: the INIT delay by vendor and family, and the setting; twenty-three planted bugs caught.
- `tests/trampoline_data_test.c`: the climb fits a page and starts with `cli; wbinvd`; the jumps land at the code page's labels through Linux's selectors; Linux's GDT, its register, the empty IDT; CR4, EFER masked, PAT, CR3, the list and entry passed on; the CPUID leaf; eighteen planted bugs caught. The bytes were checked by disassembling each mode.
- `tests/trampoline_test.c`: the pages' choice (the highest, cut at 1 MiB and to whole pages, usable only, never page 0, two touching or none); the table's two pages and their rights, nothing else, a top table above 4 GiB refused, running out of tables, the kernel's half copied; fourteen planted bugs caught.

- `tests/tsc_sync_test.c`: both halves of a run on Windows threads reading one counter, a planted offset making the new core behind, ahead, or both in turn; the verdicts and their moves, the last try; who runs or copies, with and without TSC_ADJUST and with `tsc=reliable`; the idle check; ten planted bugs caught.
- `tests/topology_test.c`: each leaf's shifts on Intel, AMD and another vendor, the order leaves are tried, the counts' rounding, the fix-up and firmware-bug lines, a core compared, Linux's lines; fourteen planted bugs caught.
- `tests/smp_count_test.c`: the counts under each setting and the limit; `tests/boot_copy_test.c`: the list's copy, the boot core found anywhere on it, broken lists refused, a release running the entry with its argument, only another listed core released; `tests/smp_arrival_test.c`: the wait on a fake clock, a core reaching its step during it, one given up after the timeout; `tests/smp_lines_test.c`: Linux's bring-up lines and their widths, the wrap, the boot core alone, the MADT's check; `tests/sort_test.c`; `tests/apic_test.c`: INIT asserted, then deasserted. Sixteen planted bugs, each caught.
- `boot-test`: the `setup_percpu` line and `Brought up 1 node, 1 CPU`. `boot-smp-test` (`--smp 4,maxcpus=8`): `nr_cpu_ids:4`, 3 to start, the loader's memory reclaimed, each core's banks, the bring-up lines, no core lost, no MADT warning. `boot-nr-cpus-test` (`--smp 4`, `nr_cpus=2`): the limit line, `nr_cpu_ids:2`, 1 to start and 2 parked, 2 CPUs up. `boot-nosmp-test` (`--smp 2`, `nosmp`): `nr_cpu_ids:2`, 0 to start, 1 parked, 1 CPU.
- Seen failing: GS never pointed at the core's copy (its first per-core write faulted on the template); a parked core never saying it arrived (with QEMU given 20 s, the boot logged it lost and kept the loader's memory; in `boot-nr-cpus-test` the boot outlasts the runner's 10 s); a core's APIC never started (its timer panicked). INIT's effect is seen only by the look above: the runner keeps no monitor answers.
