# Docs index

Every doc, one line each.

| Doc | What it is |
|---|---|
| `README.md` | What ClowderOS is, its status, requirements |
| `ROADMAP.md` | Planned and done work by phase; work order |
| `docs/research/KASLR.md` | KASLR: Linux's slide of the kernel and its walk over the regions, Limine's slide and random, our position-independent build measured; the plan |
| `docs/research/TLB.md` | TLB shootdowns: Linux's and FreeBSD's flush of every core, AMD's INVLPGB, Linux's lazy purge; our plan |
| `docs/MISTAKES.md` | Mistakes in Claude's work that can still happen, each counted; at 3, a rule, skill or hook against it |
| `docs/MISTAKES_FIXED.md` | Mistakes a hook, check or test now stops, and which one |
| `docs/LAYOUT.md` | `src/` folders and their layers |
| `docs/BUILDLOG.md` | Why things were built, what was tried and measured; the current phase, and the index of its parts |
| `docs/buildlog/phase-0.md` | The build log's first part: the planning, and phase 0 |
| `docs/buildlog/phase-1-part-1.md` | The build log's second part: phase 1 to logging, the docs checks, the boot hand-over, the log and the panic |
| `docs/buildlog/phase-1-part-2.md` | The build log's third part: phase 1 from the console on, the settings, the symbols, the banner, the review |
| `docs/buildlog/phase-2-part-1.md` | The build log's fourth part: phase 2 to the buddy's caches, the research, the mem functions, the page tables, the per-page array, the buddy |
| `docs/buildlog/phase-2-part-2.md` | The build log's fifth part: phase 2 from the slab on, random numbers, vmalloc, the stats, the stress tests, the review |
| `docs/buildlog/phase-3-part-1.md` | The build log's sixth part: phase 3 to the faults on purpose, the USB stick, the first real boot, the GDT and TSS, the interrupt table, the fault report, the IST stacks |
| `docs/buildlog/phase-3-part-2.md` | The build log's seventh part: phase 3 from ACPI's tables to the machine checks, the MADT and FADT, the APIC and IOAPICs, the TSC clock, the one-shot timer, the NMI's entry, the machine checks |
| `docs/buildlog/phase-3-part-3.md` | The build log's eighth part: phase 3's cores to the page caches, the locks, per-core data, the cores started, the topology, the vectors, the TSC across cores |
| `docs/buildlog/phase-3-part-4.md` | The build log's ninth part: phase 3 from the corrected errors' interrupts to NMIs across cores, the HPET clock, the kernel's own trampoline, the MTRRs, the boot tests at once |
| `docs/buildlog/phase-3-part-5.md` | The build log's tenth part: phase 3 from the slab's own drain to its close, the TLB shootdowns, KASLR, the reseed, serial commands, the shared timer, the laptop on both timers, the review |
| `docs/buildlog/phase-4-part-1.md` | The build log's eleventh part: phase 4 to user mode, the scheduler's six stages, the output and heredoc hooks, PELT's three stages, the plant tool, the pinned runner |
| `docs/buildlog/phase-4-part-2.md` | The build log's twelfth part: phase 4 from user mode to hello world, address spaces, the `syscall` entry, the vector registers, ELF loading, copies from user memory, `write` |
| `docs/buildlog/phase-4-part-3.md` | The build log's thirteenth part: phase 4's memory calls, a space's regions, the page fault, `mmap`, `brk`, `arch_prctl`, `mprotect`, `madvise`, `mremap` |
| `docs/buildlog/phase-4-part-4.md` | The build log's fourteenth part: phase 4 from what a libc calls on to page-table isolation, the hello worlds, processes, limits, `rseq`, the second table, the switch, PCID |
| `docs/architecture/boot.md` | The boot hand-over behind `src/boot/`, Limine's requests and checks, the command line |
| `docs/architecture/boot-tests.md` | The boot tests: QEMU's exit device and pass code, each test's command line and the lines it wants |
| `docs/architecture/boot-tests-cores.md` | The boot tests of the clock, timers, cores, NMIs, stops and machine checks |
| `docs/architecture/build.md` | The toolchain and its versions, the makefile's two rules, the kernel's flags and why, the banner, the linker script |
| `docs/architecture/docs-check.md` | The docs check: budgets, paths, index, coverage, layers, vendored headers, repeats; the report |
| `docs/OS_GUIDE.md` | Learning the OS: a chapter per phase, in prose, for a reader with a physics background |
| `docs/architecture/external.md` | Others' code in `external/`: Limine and musl's hello world, pinned and hash-checked; how the libc hello worlds are linked, glibc's by a script; the fetch script; the boot folder |
| `docs/architecture/format-check.md` | The check that every C file matches `.clang-format` |
| `docs/architecture/plant.md` | The plant tool: bugs planted on purpose from a plain-text list, the unused-name rebuild, the backup, the restore and its check |
| `docs/architecture/personal-check.md` | The git hooks refusing a commit with personal details: home folders, emails, the private list |
| `docs/architecture/qemu-runner.md` | The QEMU runner: hidden boots, the kernel's exit codes, the time limit, QMP's screendump and quit |
| `docs/architecture/hooks.md` | The Claude Code hooks: what each checks, how it is registered and tested |
| `docs/architecture/usb-stick.md` | The user's script writing the boot folder to the USB stick: the serial in a local file, the checks before any write |
| `docs/architecture/memory.md` | Memory: the kernel's `memset`, `memcpy`, `memmove`, `memcmp` in `src/lib/` and why each is built so; the early allocator, the layout, the per-page array and the buddy allocator in `src/mm/`; memory at boot |
| `docs/architecture/paging.md` | The kernel's page tables in `src/mm/`: building, unmapping and changing rights, the direct map, the kernel's image (each section's rights, read-only after init, the boot stack's guard), device memory, the switch |
| `docs/architecture/slab.md` | The slab and `kmalloc` in `src/mm/`: Linux's classes, slab sizes, the free list and its two bits a slot, encoded links and their checks, the per-core magazines, bad frees, big blocks from the buddy |
| `docs/architecture/rbtree.md` | The red-black tree in `src/lib/`: intrusive, the colour in the parent word, the caller's keys, the rules, the augmented value's update |
| `docs/architecture/vmalloc.md` | The vmalloc area in `src/mm/`: its addresses (free and busy trees, lowest fit with alignment and phase, guard pages, the boot's mappings taken over), the TLB flush, `vmalloc` and `vfree` with 2 MiB pages |
| `docs/architecture/stress.md` | The allocators' stress tests: the pattern in `src/lib/`, the kernel's own on real pages in `src/mm/` (every free page in every order, then the heap) |
| `docs/architecture/locks.md` | The spinlock in `src/arch/`, Linux's qspinlock: its word, pending waiter, MCS queue and nodes, the interrupt-saving forms; the sequence count, Linux's seqcount_t; the interrupt flag apart for the tests; what each shared structure holds; tests on threads |
| `docs/architecture/sort.md` | Linux's heapsort in `src/lib/`: why a heapsort, the heap, its cost and tests |
| `docs/architecture/stop.md` | NMIs across cores: stopping the other cores on panic as Linux's (the online cores' bitmap, the first core owning the panic, the stop vector, then NMIs, `nonmi_ipi`); every core's NMI backtrace, idle cores skipped, `panic_sys_info=all_bt`; a function run on the other cores and waited for (Linux's call-function interrupt) |
| `docs/architecture/smp.md` | The other cores, `src/smp/`: Limine's MP list in the hand-over, the counts from `nosmp`, `maxcpus=`, `nr_cpus=` as Linux's, room made for each core counted, every core moved off the loader's memory, the MADT's check, the topology from CPUID, each core's systems started, parked cores sent INIT, Linux's bring-up lines |
| `docs/architecture/per-core.md` | Per-core data in `src/arch/`, Linux's per-CPU section: `PER_CORE`, the read-only template, each core's copy through GS, `THIS_CORE` and its pointer form; what each system keeps per core |
| `docs/architecture/interrupts.md` | Exceptions in `src/arch/`: the GDT in Linux's layout and the TSS, loaded first in the boot; the interrupt table, its stubs and the fault report as they land |
| `docs/architecture/apic.md` | The local APIC in `src/irq/`: x2APIC or xAPIC chosen as FreeBSD, the bring-up in Linux's order, LINT pins from the MADT, vectors 32-255, their handlers and maps, the self-IPI check; the IOAPICs registered and cleared as Linux, the ISA table, routed lines, the COM1 check; the 8259s silenced; the DMAR's opt-out |
| `docs/architecture/time.md` | The clock in `src/time/`: cycles to ns by one multiply behind a sequence counter, the TSC's rate from CPUID or the PM timer by Linux's rules and its refinement, the invariant bit and `tsc=reliable`, `wideDivide`; the timers: a queue a core, the TSC deadline or the APIC timer one-shot, idle without a tick |
| `docs/architecture/clock-calls.md` | The date from the PC's battery clock and how it is read safely; `clock_gettime`, `clock_getres`, `gettimeofday`, `time`: which clock answers what; CPU time split into user mode and the kernel, `times`; `getrusage`'s page faults, switches and peak memory |
| `docs/architecture/vdso.md` | The vDSO in `src/vdso/`: the library in every program that tells the time, the core's number and random bytes without a system call, the clock's page it reads, how it is built and placed, `vdso=0` |
| `docs/architecture/sched-cores.md` | Threads across cores: which cores share a core and a last-level cache, built once all are up; placement on wake; a thread's lifetime; the stress test |
| `docs/architecture/sched-balance.md` | Balancing: the pull before idling and the kick to an idle core, weighing PELT's load, util and runnable within Linux's margins |
| `docs/architecture/sched-pelt.md` | Load tracking: Linux's PELT averages of how busy each thread and core has been, kept at each event of the fair queue, read as of now without the lock |
| `docs/architecture/pcid.md` | PCID in `src/arch/`: TLB entries kept by number over address space switches and page-table isolation's, six slots a core, what each flush reaches, the pretend TLB of its tests |
| `docs/architecture/pti.md` | Page-table isolation against Meltdown in `src/mm/`: which CPUs, `pti=`, a program's second table, the entry area, the switch at every entry and exit |
| `docs/architecture/retpolines.md` | The kernel's calls and jumps by pointer and its returns, in `src/arch/`: the thunks, the forms the boot picks from, ITS, the lists the build makes |
| `docs/architecture/between-programs.md` | Defences between programs in `src/speculation/`, `src/sched/` and `src/syscall/`: IBPB, STIBP and store bypass at a thread switch, asked for by `prctl` |
| `docs/architecture/safe-return.md` | Returns on AMD's Zen 1 to 4, in `src/arch/`: safe RET in its two forms, Retbleed's untraining, IBPB at entry, where they lie, an interrupt between the safe return's instructions |
| `docs/architecture/code-patching.md` | The kernel's code patched once at boot to fit the CPU, in `src/arch/` and `src/init/`: NOPs replaced by CLAC, STAC, the `swapgs` LFENCEs, VERW and the branches' defences where wanted |
| `docs/architecture/speculation.md` | Speculation defences in `src/speculation/`: this CPU's flaws by Linux's lists, a defence chosen for each, `mitigations=` and the flaws' own settings |
| `docs/architecture/address-spaces.md` | Address spaces in `src/mm/`: a root sharing the kernel half, zeroed user pages, regions, freed at the last reference; the page fault (zero page, pages on first touch, the stack grown); a core loading one only when it changes or its entries did, kernel threads borrowing it |
| `docs/architecture/mmap.md` | `mmap` and `munmap` for anonymous memory in `src/mm/mmap.c` and `src/syscall/mmap.c`: Linux's checks and codes, where a mapping goes (hint, top-down, bottom-up fallback, `MAP_32BIT`, `MAP_FIXED`), the overcommit guess, populate; `brk` (`src/mm/brk.c`, `src/syscall/brk.c`): the heap grown and shrunk, its gaps and refusals; `mprotect`'s checks and charge; `madvise` (`src/mm/madvise.c`): pages dropped or mapped ahead, advice kept as flags; `mremap` (`src/mm/mremap.c`): blocks resized and moved, where to, what waits for `fork` |
| `docs/architecture/syscalls.md` | System calls and user mode in `src/arch/` and `src/syscall/`: each core's MSRs, the `syscall` entry and its frame, `sysret` or `iret`, Linux's numbers, the dispatch, unknown calls logged, user threads |
| `docs/architecture/segments.md` | FS and GS in `src/arch/` and `src/syscall/`: `arch_prctl`, FSGSBASE and `nofsgsbase`, a thread's selectors and bases kept over switches |
| `docs/architecture/user-access.md` | Copies from and to user memory in `src/arch/` and `src/lib/`: Linux's range check, STAC and CLAC around one `rep movsb`, the exception table sorted at boot and searched on a kernel fault |
| `docs/architecture/fpu.md` | The vector registers in `src/arch/`: the method and size from CPUID, each core's setup, a thread's area and first state, saved at a switch, loaded on return to user mode unless still held |
| `docs/architecture/sched.md` | Threads in `src/sched/`: a thread's stack and struct, the switch between stacks and a new thread's first frame, each core's idle thread and run queue, exiting, the stack cache, the stack watch |
| `docs/architecture/acpi.md` | ACPI's tables in `src/acpi/`: the RSDP checked, the XSDT or RSDT, each table's header, Linux's log lines, checksums on first use, `acpi=` |
| `docs/architecture/random.md` | Random numbers: ChaCha20 in `src/lib/`, the generator with fast key erasure and `randomBelow`, seeding at boot from RDSEED and RDRAND in `src/random/`, the panic without them |
| `docs/architecture/commands.md` | Serial commands: lines typed over COM1 in `src/lib/`, checked as untrusted input, the command table and each command in `src/init/`, `serial_commands`, the runner's `--serial-when` |
| `docs/architecture/text-format.md` | The kernel's own printf in `src/lib/`: conversions, flags, widths, lengths, bounds |
| `docs/architecture/log.md` | The log in `src/log/`: writing a line, Linux's levels, the ring, consoles, the serial port, deferred lines (an NMI's), the panic and its call stack |
| `docs/architecture/nmi.md` | The NMI: Linux's nested-NMI entry, the latch, the handlers, port 0x61's reasons, the unknown NMI and its settings; irq work and the rate limit |
| `docs/architecture/mce.md` | Machine checks: the banks set up a core (SMCA's McaX, the quirks), the bootlog, CMCI and AMD's interrupts, storms, the poll and its interval, Linux's record lines, `mce=` |
| `docs/architecture/console.md` | The screen console in `src/log/`: fonts drawn as text, the script turning them into C, the glyph lookup, both fonts and Linux's rule picking one, the cell grid, the panic screen |
| `docs/architecture/settings.md` | The command line read as Linux reads it: words, quotes, `=`, `--`, names; booleans, numbers and sizes by Linux's rules; the settings tables in `src/settings/` |
| `docs/architecture/elf.md` | ELF programs: the header and program headers checked as untrusted input into a plan of segments, Linux's errors and ours |
| `docs/architecture/exec.md` | Loading programs in `src/proc/`: a space made from a checked file, segments and stack mapped as Linux maps them, Linux's random layout, `norandmaps`; the boot test's Linux programs |
| `docs/architecture/processes.md` | Processes in `src/proc/`: what threads share, the exit, the limits (`prlimit64`); every thread's ID in `src/sched/`, the ID tree in `src/lib/`, `getpid` and its kin |
| `docs/architecture/rseq.md` | Restartable sequences in `src/syscall/`: the `rseq` call, a thread's core number kept in its memory, a critical section started over after a switch |
| `docs/architecture/symbols.md` | Naming addresses: the kernel ELF's symbol table read as untrusted input, the sorted table and its search, names in the panic's call stack |
| `docs/architecture/tests.md` | The unit test framework: checks, how values print, registration, `REQUIRE`'s stop; the progress bar and the visible run |
| `docs/research/OS_PLAN.md` | How the OS is designed and why: boot, toolchain and testing, memory, the scheduler, speaking Linux, files, drivers, the phase plan |
| `docs/research/NVIDIA.md` | The GPU path: NVIDIA's open module behind our glue, its user-space driver unchanged, NVK as the fallback |
| `docs/research/BOOT.md` | What to check in Limine's hand-over, from its protocol and how Linux, FreeBSD, Managarm, Asterinas and Haiku do it |
| `docs/research/LOGGING.md` | Serial logging and panics: levels, the log buffer, the serial port, call stacks and symbols, from Linux, FreeBSD, Haiku, Managarm and Asterinas |
| `docs/research/CONSOLE.md` | The framebuffer console: the cell grid, never reading the screen, write-combining, fonts and their sizes, the panic screen, from Linux, the BSDs, Haiku, Managarm, Asterinas and Flanterm |
| `docs/research/SETTINGS.md` | Kernel settings and the command line: Linux's words, quotes, values, unknown words and messages; FreeBSD's tunables; how Managarm and Asterinas declare theirs; the plan |
| `docs/research/MEMORY.md` | Memory: physical pages (buddy, per-core caches), paging (layouts, the direct map, permissions, PAT), the slab and heap, the mem functions; the plan |
| `docs/research/VMALLOC.md` | The vmalloc area: finding free ranges (Linux's tree, vmem's lists), guard pages, freeing and the TLB, the boot's early mappings; the plan |
| `docs/research/STRESS.md` | Stress tests and memory stats: how Linux, FreeBSD, Haiku, Managarm and Asterinas stress their allocators; Linux's boot line and `/proc` files for memory; the plan |
| `docs/research/RANDOM.md` | Random numbers: RDRAND and RDSEED and their speed, Linux's and FreeBSD's ChaCha20 generators, the slab's hardening; the plan |
| `docs/research/INTERRUPTS.md` | Exceptions and the interrupt table: the GDT and TSS, gates, entry stubs, IST stacks, what a kernel fault prints, from Linux, the BSDs, Managarm, Asterinas, Haiku and the manuals; the plan |
| `docs/research/ACPI.md` | ACPI's tables (RSDP, XSDT, MADT, FADT): finding, checking, mapping, what Linux prints, from the spec, Linux, FreeBSD, Managarm, Asterinas, SerenityOS and QEMU; when uACPI runs; the plan |
| `docs/research/APIC.md` | The local APIC and x2APIC, the IOAPIC and the old PICs: who turns x2APIC on, bring-up order, vectors, routing, level EOI, the machines, from Linux, FreeBSD, Managarm, Haiku, Asterinas, SerenityOS and QEMU; the plan |
| `docs/research/TIME.md` | The clock and timers: the invariant TSC, its frequency and calibration, cycles to ns, the TSC deadline and APIC timer, which machine gets which, no ticks at idle; the plan |
| `docs/research/HPET.md` | The HPET as a second clock: its registers and ACPI table, Linux's checks and ratings, read costs, the PM timer after it, from the spec, Linux, FreeBSD, Managarm, Haiku, Asterinas and QEMU; the plan |
| `docs/research/NMI_MCE.md` | NMI and machine checks: NMI blocking and the IST, Linux's nested-NMI entry, port 0x61, the MCA banks and SMCA, Linux's grades and polling, QEMU's injection, from Linux, the BSDs, Managarm, Asterinas, Haiku and the manuals; the plan |
| `docs/research/TIMER_BROADCAST.md` | A timer to fall back on: Linux's tick broadcast and dummy APIC timer, FreeBSD's global HPET forwarded by IPI, the HPET's arming check, the PIT; the plan |
| `docs/research/NMI_CORES.md` | NMIs across cores: Linux's stop of other cores on panic, backtraces of every core by NMI, Intel's #MC rendezvous (Monarch, timeouts); the plan |
| `docs/research/MCE_INTERRUPTS.md` | Corrected errors by interrupt: Intel's CMCI, AMD's threshold counters and deferred errors, the extended LVT, Linux's storms, from Linux, FreeBSD and the manuals; the plan |
| `docs/research/SMP.md` | All cores started: Limine's MP feature and INIT-SIPI-SIPI, per-core data (Linux's section, FreeBSD's struct), qspinlock, vectors a core, the TSC across cores, sizes from the core count; the plan |
| `docs/research/TRAMPOLINE.md` | Our own trampoline: INIT-SIPI-SIPI and its delays, the page below 1 MiB, the climb to 64-bit mode, parallel start, offline and sleep, from Linux, the BSDs, Managarm, Haiku, Asterinas and Limine; the plan |
| `docs/research/MTRR.md` | MTRRs on every core: why they can differ, Linux's copy (cache off, compare, write), its warnings and AMD's SYSCFG bit, from Linux, Limine, FreeBSD, OpenBSD and Haiku; the plan |
| `docs/research/SCHEDULER.md` | Threads and the scheduler: stacks, the switch, FPU state, EEVDF (lag, deadlines, the tree), no tick, preemption, sleeping and waking, cores sharing work, games' schedulers, from Linux, ULE, Haiku, Managarm, Asterinas, scx_lavd and the paper; the plan |
| `docs/research/PELT.md` | Load tracking: Linux's PELT (its sums, constants, updates, util_est, moves), Linux without a tick, ULE, Haiku and Managarm's average read as of now; the plan |
| `docs/research/USER_MODE.md` | User mode: the `syscall` entry and its `sysret`/`iret` returns, interrupts from user mode and GS, address spaces sharing the kernel half, the vector registers, from Linux and FreeBSD; the plan |
| `docs/research/FAULTS.md` | Page faults in user memory: Linux's regions, maple tree, per-region locks, zero page and stack growth; FreeBSD, Haiku, Asterinas, Managarm; the plan |
| `docs/research/MPROTECT.md` | `mprotect`, `madvise` and `mremap`: who calls them, Linux's `PROT_NONE` entries and moved page tables, FreeBSD's; the plan |
| `docs/research/PROCESSES.md` | Processes, their IDs and limits: what Linux does, the struct, the ID tree, which limits are enforced; the stages |
| `docs/research/LIBC_START.md` | What musl and glibc call as a program starts, measured on Whisker; Linux's answers; the plan; where the tests' libcs come from |
| `docs/research/RSEQ.md` | Restartable sequences: what they are for, Linux v7.4's two behaviours, its checks and slice extension; the design; what waits for `clone` and signals |
| `docs/research/VDSO.md` | The vDSO and the clocks: what musl and glibc look for, Linux's data page and mappings, `getcpu` and `getrandom` in it; the design without a tick, the stages |
| `docs/research/SPECULATION.md` | Spectre v2, SRSO, MDS, TSA: what Linux does on Kaby Lake and Zen 4, its boot-time patching, the cost; the plan and stages |
| `docs/research/KPTI.md` | Page-table isolation against Meltdown: Linux's two tables, entry area, CR3 switches and PCID; the design and stages; what QEMU cannot test |
| `docs/research/ELF.md` | Loading ELF programs: Linux's checks, mapping, initial stack, auxiliary vector, registers and randomization; FreeBSD, Managarm, Asterinas and Haiku; the plan |
| `docs/research/APPS.md` | Apps in Caracal, the user's language: why it fits, Wayland spoken directly, calling C for the GPU |
| `docs/research/STEAM.md` | What Steam, Proton and Overwatch's anti-cheat need from the kernel |
| `.claude/rules/docs.md` | The docs rules: a home for each kind of fact, the writing style, size budgets |
| `.claude/rules/code-style.md` | Code style: 1TBS, names, C23, errors, modular folders |
| `.claude/rules/working.md` | Working with the user: explain first, choices, one item at a time, runs they check by eye, git |
| `.claude/rules/tooling.md` | Tooling on this Windows PC: PowerShell builds, edits without heredocs, line endings, planted bugs |
| `.claude/skills/compact-docs/SKILL.md` | Shrinking a doc under its budget without losing a fact |
| `.claude/skills/docs-review/SKILL.md` | The docs review at the end of a phase |
| `.claude/skills/drive-qemu/SKILL.md` | Booting the kernel in QEMU: the runner, the log, the screen, none left running |
| `.claude/skills/add-test/SKILL.md` | Writing a unit test: checks, naming, seeing it fail |
| `.claude/skills/merge-branch/SKILL.md` | Merging a finished branch: `--no-ff`, the suite on `main` only if it moved, pushed, deleted here and on GitHub |
| `.claude/skills/new-session/SKILL.md` | Ending a session: everything committed and pushed, nothing left running, the docs and the progress note up to date |
