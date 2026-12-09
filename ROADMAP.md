# Roadmap

ClowderOS: an operating system written from scratch, its kernel in C, for games, productivity and media. It speaks Linux's language at both edges, so Steam, Proton and NVIDIA's own driver run on it unchanged.

Each phase ends with a **milestone**: something you can run and see. A phase is done when every step is ticked, its milestone works, has tests, and the user has checked it. Each phase closes with the `docs-review` skill and a chapter in `docs/OS_GUIDE.md`, the guide to the OS for a reader with a physics background.

Each step is one short line: what it builds, its branch names (for `git log`) and the doc holding its plan; a finished phase keeps every ticked step. Research and the reasons for this order: [docs/research/OS_PLAN.md](docs/research/OS_PLAN.md).

**Principles**
- Useful at every phase: a shell long before a desktop, a desktop long before Steam.
- Linux's interface is the boundary: programs and NVIDIA's driver see Linux; inside, the design is ours.
- Linux's own test suites (LTP, gVisor's tests, kselftest) are the judge, with a shrinking list of expected failures.
- Never write to a disk not on the allow list; real machines (the test laptop, then the dev PC) boot only when the user asks.
- No personal information in the repo, so it can go public: machine-specific values live in git-ignored files.
- Modular: a folder per system behind its header; drivers, file systems and system calls plug in.
- Cost grows with what is used, not with what exists; idle costs nothing, so games get the machine.
- Measure before optimising.

**Order of work:** as the phases and their steps sit in this file. In phase 4, the first user program comes before the scheduler's later refinements, so they are measured against real programs and built on user mode's paths (the user's choice, Dec 5, 2026).

**Status:** phase 3 done, checked by the user on the test laptop (Dec 4, 2026); now phase 4. The dev PC boots when the user wants.

---

## Phase 0: Foundations (done, Nov 25 2026)

- [x] Repo (private), `.gitattributes` (LF), `.gitignore`, `README.md`; `CLAUDE.md` in GameEngine's sections, hard rules (`repo-setup`)
- [x] Docs skeleton: `docs/INDEX.md`, `LAYOUT.md`, `BUILDLOG.md`, `.claude/rules/docs.md`; skills `compact-docs`, `docs-review` (`docs-skeleton`)
- [x] Toolchain: Clang, lld, QEMU and OVMF installed, versions recorded; make with the kernel and test rules (`toolchain`)
- [x] `compile_commands.json` from Clang's `-MJ`, so VS Code shows errors while editing (`compile-commands`)
- [x] `.clang-format` for C (1TBS), a hook formatting each edited file (`clang-format`)
- [x] Our own C test framework: tests register themselves, `CHECK` and `REQUIRE` print both values; `add-test` skill (`test-framework`)
- [x] The visible test runner (`tools/visible_tests.ps1`, the progress bar), from Ocelot (`visible-tests`)
- [x] `tools/docs_check.py` from Ocelot: budgets, paths, index, layers, repeats, roadmap lines (`docs-check`)
- [x] Claude Code hooks: forbidden flags, commits on `main`, slow runs, leftover QEMU (`claude-hooks`)
- [x] Privacy check before each commit: words from a private list outside the repo, emails, home folders, serial numbers (`privacy-check`)
- [x] Docs hooks: facts gone from every doc; the reminder naming code whose architecture doc did not change (`docs-hooks`)
- [x] Limine fetched by a script, pinned and hash-checked into `external/`; the UEFI boot folder built by make (`limine`)
- [x] The QEMU runner: hidden, serial log, `isa-debug-exit` codes, QMP for `screendump` and `quit` (`qemu-runner`)
- [x] The `drive-qemu` skill; a boot test that runs in seconds (`boot-test`)

**Milestone:** a test kernel boots hidden in QEMU, logs over serial, and exits with a code. ✔ (`make boot-test` boots it and passes; the serial log holds the firmware's and Limine's lines, the kernel's own logging is phase 1's)

## Phase 1: Boot and screen (done, Nov 25-26 2026)

- [x] Docs checks for what slipped in phase 0: claims kept true, not only paths (`tools/docs_check.py`)
  - [x] 1. README's status names the same phase as the roadmap's (`docs-check-status`)
  - [x] 2. Every `make <target>` a doc names is a target of the makefile (`docs-check-make-targets`)
  - [x] 3. Every Markdown link to a repo file points to one that exists (`docs-check-links`)
  - [x] 4. No "(phase N)" or "once built" about a phase that is done (`docs-check-done-phases`)
- [x] Limine's hand-over read and checked: memory map, framebuffer, the kernel's addresses ([plan](docs/research/BOOT.md))
  - [x] 1. The four answers asked for and copied into our own types behind `src/boot/boot.h` (`boot-handover-copy`)
  - [x] 2. The memory map checked: sorted, no wrap, usable entries aligned and apart, some usable memory (`boot-check-memory-map`)
  - [x] 3. The kernel's address and the direct map's offset checked (`boot-check-addresses`)
  - [x] 4. The framebuffer checked, sized by its pitch; a bad one means no screen, not a stop (`boot-check-framebuffer`)
- [x] Serial logging with levels; a panic with the message, the call stack and an ASCII cat, over serial ([plan](docs/research/LOGGING.md))
  - [x] 1. Our own formatter in `lib/`: Linux's printf subset, no floats, raw `%p` (`log-format`)
  - [x] 2. The serial port: COM1 at 115200, checked by loopback, bounded waits, `\r` before `\n` (`log-serial`)
  - [x] 3. Linux's eight levels, the 64 KiB log buffer, the `[time] boot:` prefix; boot stops print their reason (`log-levels`)
  - [x] 4. The panic: message, ASCII cat, frame-pointer call stack, a guard; a boot test that panics on purpose (`log-panic`)
- [x] The runner's `--visible`: QEMU in a window when the user asks, the run waiting for them to close it (`runner-visible`)
- [x] A framebuffer console in our own bitmap font; the panic screen: a pixel-art cat pushing the kernel off a table ([plan](docs/research/CONSOLE.md))
  - [x] 1. The font as readable text, a tested script making it C; 8×16 ASCII; glyphs looked up by code point (`console-font`)
  - [x] 2. The cell grid, glyphs drawn in the screen's colours, UTF-8, scrolling, rotation; tested on Windows (`console-draw`)
  - [x] 3. The screen as a log console, colours by level; a boot test reading the screen back as text (`console-boot`)
  - [x] 4. The 16×32 font, the size picked by Linux's rule; Latin-1, box drawing, blocks (`console-font-large`)
  - [x] 5. The panic screen: the pixel-art cat, the reason, the newest log lines (`console-panic`)
  - [x] 6. The panic screen keeps 3 blank rows between the reason and the log, room for the art (`panic-screen-gap`)
- [x] Kernel settings in one named place each, set from the kernel's command line ([plan](docs/research/SETTINGS.md))
  - [x] 1. Linux's command line read to the letter: words, quotes, `=`, `--`; its booleans, numbers, sizes (`settings-parse`)
  - [x] 2. Settings tables in `settings/`: typed, ranged, applied once; bad values and unknown words as Linux (`settings-apply`)
  - [x] 3. The first settings: `loglevel=`, `quiet`, `debug`, `console.font=`, the test switches; a long line cut (`settings-first`)
- [x] Function names for call stacks, from the kernel ELF's own symbol table, for the real PC ([plan](docs/research/LOGGING.md))
  - [x] 1. The ELF's symbol table checked as untrusted input and copied into a sorted table; the search (`symbols-table`)
  - [x] 2. Limine's file in the hand-over; names in the panic's call stack, as Linux's `%pB`; a boot test (`symbols-panic`)
- [x] A banner as Linux's first boot line: name, version, compiler, commit date; then "Hello!" (`hello-banner`)

**Milestone:** "Hello" on screen in QEMU. ✔ (the banner and `Hello!` drawn in our own font, the log in colour, the panic screen's cat; the real PC moved to phase 3, where real hardware first differs)

## Phase 2: Memory (done, Nov 26-Dec 1 2026)

- [x] Research: physical pages, paging, the slab, the mem functions; the plan ([plan](docs/research/MEMORY.md)) (`research-memory`)
- [x] `memset`, `memcpy`, `memmove`, `memcmp` in `lib/`: `rep stosb`, and `rep movsq` as Xen on Zen 3 and 4 (`lib-memory`)
- [x] Our own page tables, 4-level, Asterinas's layout ([plan](docs/research/MEMORY.md))
  - [x] 1. An early allocator taking pages from the memory map, as Linux's memblock (`memory-early`)
  - [x] 2. The direct map of RAM only, in 1 GiB, 2 MiB, 4 KiB pages; never executable (`paging-direct-map`)
  - [x] 3. The kernel W^X, its boot stack with a guard page; device memory (the framebuffer WC) in the vmalloc area (`paging-kernel-image`)
  - [x] 4. Linux's PAT; NX, WP, SMEP, SMAP, UMIP, PGE; switched to, on our own stack, the console moved (`paging-switch`)
- [x] Physical memory: the buddy allocator ([plan](docs/research/MEMORY.md))
  - [x] 1. The per-page array (64 bytes a page or less), mapped only where RAM is (`page-array`)
  - [x] 2. Orders 0-10, merging inside regions; the first 1 MiB never handed out; below 4 GiB kept for devices (`buddy-orders`)
  - [x] 3. Double and bad frees panic, the array's gaps one zero page; zeroed by `init_on_alloc`, on by default; loader memory reclaimed (`buddy-checks`)
  - [x] 4. Per-core caches for orders 0-3, as Linux's, an array per core from the start (`buddy-cache`)
- [x] Random numbers: ChaCha20 a core, seeded from RDSEED and RDRAND at boot ([plan](docs/research/RANDOM.md)) (`random`)
- [x] The slab and the kernel heap ([plan](docs/research/MEMORY.md))
  - [x] 1. Linux's classes (8 B-8 KiB, 96, 192), bigger to the buddy; `kmalloc`, `kfree`; every double free caught (`slab-classes`)
  - [x] 2. Per-core magazines as Linux's sheaves: a main and a spare a core and class; a shared store, 10 full at most (`slab-magazines`)
  - [x] 3. A free slot's link XORed with a secret and its address, as Linux's; every decoded link checked to be a slot (`slab-encoded-links`)
  - [x] 4. Each new slab's slots in a fresh random order, not a rotation of one order as Linux's ([plan](docs/research/RANDOM.md)) (`slab-shuffle`)
  - [x] 5. Linux's min_partial of empty slabs kept a cache; the buddy, out of pages, asks reclaimers: the slab's drain (`slab-reclaim`)
  - [x] 6. A red-black tree in `lib/`, augmented by a callback, as Linux's ([plan](docs/research/VMALLOC.md)) (`rbtree`)
  - [x] 7. The vmalloc area's addresses: Linux's lowest fit with alignment, guard pages, the boot's mappings taken over (`vmalloc-addresses`)
  - [x] 8. Unmapping, tables kept as Linux's; the TLB flushed a page at a time up to 33 pages, whole above (`vmalloc-unmap`)
  - [x] 9. `vmalloc`, `vzalloc`, `vfree`: 2 MiB pages where they fit; pages and range freed only after the flush (`vmalloc-pages`)
  - [x] 10. `iounmap`; a failed `ioMap` undone; a boot test of a bad `vfree` (`iounmap`)
- [x] Stress tests on Windows (allocator logic) and in QEMU (real pages); memory stats on screen ([plan](docs/research/STRESS.md))
  - [x] 1. Counters in the allocators; Linux's `Memory:` boot line and `/proc/buddyinfo`'s lines in the log (`memory-stats`)
  - [x] 2. Buddy, slab and vmalloc: 100,000 random steps each against a model, blocks patterned by address (`stress-host`)
  - [x] 3. vmalloc: a 2 MiB page over an empty table left by a freed buffer, freed after a flush (`vmalloc-huge-over-table`)
  - [x] 4. `test-stress` in QEMU: every free page taken in every order, patterned, checked, given back (`test-stress`)
  - [x] 5. The screen test reads the `Memory:` and `DMA32` lines back from QEMU's picture (`memory-stats-screen`)

**Milestone:** memory stats on screen; stress tests pass. ✔ (Linux's `Memory:` and buddyinfo lines on screen, read back by `boot-screen-test`, checked by the user Dec 1 2026; the stress tests on Windows and in QEMU)

## Phase 3: Interrupts, time, cores (done, Dec 1-4 2026)

- [x] A USB stick image; the test laptop's disk checked expendable, BitLocker off or its key saved, Secure Boot off ([plan](docs/architecture/usb-stick.md))
  - [x] 1. A hook refusing Claude's disk-writing commands (diskpart, Format-Volume, Clear-Disk, dd, raw drives) (`disk-write-hook`)
  - [x] 2. The stick's checks, tested: serial from a git-ignored file, on USB, not boot or system, 2 GiB-256 GB (`usb-stick-checks`)
  - [x] 3. The user's script: GPT, one 1 GiB FAT32 partition, `build/boot/` copied and read back (`usb-stick-write`)
  - [x] 4. The laptop, by the user: its disk expendable, BitLocker off; Secure Boot off (Dec 1 2026)
- [x] The first real boot: the test laptop (Intel Kaby Lake, no serial port: the screen only), from the stick (`first-real-boot`)
- [x] Exceptions and the interrupt table, with the panic screen on faults ([plan](docs/research/INTERRUPTS.md))
  - [x] 1. Our GDT in Linux's layout and a TSS, loaded first in the boot, CS reloaded (`gdt-tss`)
  - [x] 2. The `.S` rule, 256 entry stubs, the IDT of interrupt gates, one C entry; every vector panics (`idt-stubs`)
  - [x] 3. Linux's oops lines, the call stack from the faulting frame; a boot test of `ud2` and a null read (`exception-report`)
  - [x] 4. IST stacks for #DF, NMI, #MC, #DB from vmalloc; a #DF in a guard page says the stack guard was hit (`ist-stacks`)
  - [x] 5. Page rights changed after mapping; the IDT's page read-only once filled (`idt-readonly`)
- [x] Faulting on purpose, as Linux's lkdtm: writing code or read-only data; running rodata, stack, kmalloc, vmalloc (`boot-fault-wx`)
- [x] ACPI's tables by our own code in `src/acpi/`, as Linux reads and prints them ([plan](docs/research/ACPI.md))
  - [x] 1. The RSDP from Limine, checked; the XSDT (RSDT without one); each table mapped read-only and logged (`acpi-tables`)
  - [x] 2. The MADT: CPUs, IOAPICs, overrides, NMIs, Linux's rules and lines; the runner's `--smp` (`acpi-madt`)
  - [x] 3. The FADT: SCI, boot-architecture bits, PM timer, reset register; short FADTs, 32/64-bit fields (`acpi-fadt`)
- [x] The visible runner past its bar: a line a check, a progress line a boot test (`runner-progress`)
- [x] x2APIC, IOAPIC; the invariant TSC as the clock, the deadline timer or the APIC timer ([plan](docs/research/APIC.md), [time](docs/research/TIME.md))
  - [x] 1. The local APIC: x2APIC, else xAPIC; Linux's bring-up, LINT pins from the MADT; the 8259s masked (`apic-local`)
  - [x] 2. The IOAPICs: Linux's checks, cleared, the ISA table from overrides, a GSI routed; COM1's interrupt (`apic-ioapic`)
  - [x] 3. The clock interface, real and fake; the TSC's rate (CPUID, else the PM timer), ns by one multiply (`tsc-clock`)
  - [x] 4. One timer a core: TSC deadline, else the APIC timer one-shot; idle halts; the rate refined at 1 s (`timer-oneshot`)
- [x] NMI and #MC handled, not panics: Linux's nested-NMI entry, the machine-check banks read and logged ([plan](docs/research/NMI_MCE.md))
  - [x] 1. An NMI-safe log queue a core; Linux's nested-NMI entry, latch, port 0x61, its messages and settings (`nmi-entry`)
  - [x] 2. The banks set up a core (SMCA's McaX on AMD), leftovers from before the reset logged, a 5-min poll (`mca-poll`)
  - [x] 3. The #MC handler: Linux's grades, the banks logged and cleared, MCIP cleared, a panic when it must (`mce-handler`)
- [x] Corrected errors by interrupt on real machines that have one: Intel's CMCI, AMD's threshold and deferred ([plan](docs/research/MCE_INTERRUPTS.md))
  - [x] 1. Intel's CMCI: banks claimed as Linux's, the LVT on 0xf9, owned banks read on it; no timer with nothing to poll (`mce-interrupts`)
  - [x] 2. Linux's storms: 5 errors in 64 s and the bank is polled each second; 30 quiet polls end it (`mce-interrupts`)
  - [x] 3. AMD's threshold and deferred interrupts: the extended LVT, SMCA's bits, MISC counters at 1 (`mce-interrupts`)
- [x] All cores started, per-core data, locks (IOAPIC's too), vectors a core; no idle ticks; slab sizes by core count ([plan](docs/research/SMP.md))
  - [x] 1. Linux's qspinlock, interrupt-saving forms; the log, IOAPIC, allocators, vmalloc and vectors under locks (`smp-locks`)
  - [x] 2. Per-core data as Linux's section, read through GS; each core's copy of today's boot-core state (`per-core-data`)
  - [x] 3. Limine's MP list in the boot information; nr_cpus, maxcpus, nosmp; lock nodes, caches, magazines by count (`smp-release`)
  - [x] 4. Every core moved off the loader's memory before its reclaim: kernel tables, stack, GDT, TSS, IDT, GS (`smp-release`)
  - [x] 5. Each core started: APIC, timer, banks, random, NMI, then idle; parked ones sent INIT; MADT checked (`smp-release`)
  - [x] 6. The topology from CPUID as Linux's (0x1F, 0xB, AMD's leaves): package, die, core, thread; `CPU topo:` lines (`smp-spread`)
  - [x] 7. A vector map a core: an edge line to the online core with the most free, a level line free on all (`smp-spread`)
  - [x] 8. Linux's TSC warp test with TSC_ADJUST, a package's first core only; a warp left parks the core (`smp-spread`)
  - [x] 9. The page caches' high mark: Linux's low watermark over the cores, at least 4 batches (`smp-spread`)
- [x] The HPET as a second clock, for machines whose TSC cannot be the clock (Linux's fallback; a slower read) ([plan](docs/research/HPET.md))
  - [x] 1. The HPET's ACPI table read and checked, its registers mapped; Linux's checks and lines (`hpet-clock`)
  - [x] 2. One counter interface: the TSC calibrated and refined against the HPET first, then the PM timer (`hpet-clock`)
  - [x] 3. The clock on the HPET or PM timer, narrow counters stretched, the APIC timer against it, settings, boot tests (`hpet-clock`)
- [x] Our own trampoline starts every core at boot (INIT-SIPI-SIPI, as Linux's), not Limine ([plan](docs/research/TRAMPOLINE.md))
  - [x] 1. Its two pages below 1 MiB, the code page read-only; its page table, a 1:1 map of only those pages (`own-trampoline`)
  - [x] 2. The climb as Linux's trampoline_64.S, no stack, no relocations; each core finds its stack by APIC ID (`own-trampoline`)
  - [x] 3. The sender as Linux's: INIT, two SIPIs, delays by vendor, `cpu_init_udelay=`, ESR checks, messages (`own-trampoline`)
  - [x] 4. The cores from the MADT before memory's sizes; Limine's MP request and the loader-memory move dropped (`own-trampoline`)
- [x] MTRRs synced on each core as Linux's `mtrr_ap_init`, which Limine did before our trampoline ([plan](docs/research/MTRR.md))
  - [x] 1. The boot core's MTRRs read as Linux's; `MTRRs disabled by BIOS`; `mtrr=debug` prints them (`mtrr-sync`)
  - [x] 2. Each core's copied as it arrives: caches off, only what differs; AMD's SYSCFG bit; Linux's warnings (`mtrr-sync`)
- [x] The APIC timer's measurement survives a busy host: Linux's bracket limit, three tries, the panic's reason (`apic-timer-retry`)
- [x] Boot tests 4 at once (`make -j`), output whole, the bar counting as they end (`parallel-boot-tests`, `boot-tests-four`)
- [x] A timer to fall back on when the APIC timer's measure fails, as Linux's broadcast (the HPET), not a panic ([plan](docs/research/TIMER_BROADCAST.md))
  - [x] 1. The broadcast, pure: each core's deadline in one table, the earliest armed, due cores run or sent 0xec (`timer-broadcast`)
  - [x] 2. Device vectors' handlers a table a core, as Linux's vector_irq: one given back left another's (`timer-broadcast`)
  - [x] 3. The HPET's comparator 0 one-shot on IRQ 0, Linux's arming check; `noapictimer`; boot tests on 1 and 4 cores (`timer-broadcast`)
  - [x] 4. The PIT one-shot when there is no HPET, at most 27 ms a wait; a boot test with QEMU's HPET off (`timer-broadcast`)
- [x] NMIs across cores (stop on panic, backtraces of all), the #MC rendezvous of Intel's broadcast ([plan](docs/research/NMI_CORES.md))
  - [x] 1. A panic claims the machine and stops the other cores: stop vector, 1 s, then NMIs; online bitmap (`nmi-cores`)
  - [x] 2. Backtraces of every core by NMI, Linux's guard, 10 s wait and lines; `panic_sys_info=all_bt` (`nmi-cores`)
  - [x] 3. Intel's broadcast #MC rendezvous: Linux's Monarch, counters, timeouts; stopped cores stay out (`nmi-cores`)
- [x] Each core drains its own slab magazines when memory runs out, as FreeBSD's `sched_bind`; before cores allocate
  - [x] 1. Linux's call-function interrupt (0xfc): a function run on the other cores, waited for (`slab-own-drain`)
  - [x] 2. The slab asks each core to empty its own magazines, with interrupts on; tests where cores run out (`slab-own-drain`)
  - [x] 3. A boot check: every core fills its magazines by the call, the boot core drains, none left (`slab-own-drain`)
- [x] `docs/MISTAKES.md`, each mistake counted; hooks: heredoc backslashes, same-command branches, the roadmap line (`mistakes-log`)
- [x] The format hook tells Claude when clang-format splits a string literal (`docs/MISTAKES.md`, count 3) (`split-literal-hook`)
- [x] TLB shootdowns across cores, AMD's `invlpgb` when present; freed pages reused only after every flush (`tlb-shootdowns`)
  - [x] 1. A flush reaches every core: `invlpgb` where the CPU has it, else the call-function interrupt; a boot check (`tlb-shootdowns`)
  - [x] 2. Freed ranges wait on a list for one flush: past Linux's cap, on low memory, when addresses run out (`tlb-shootdowns`)
  - [x] 3. Frees with interrupts off only queue; a boot check freeing in an interrupt handler (`tlb-shootdowns`)
- [x] KASLR from RDSEED: the kernel and the direct map, vmalloc and page array at random places ([plan](docs/research/KASLR.md))
  - [x] 1. The kernel position-independent, slid by Limine; the boot check, symbols and the panic's offset follow (`kaslr`)
  - [x] 2. The direct map, vmalloc and page array moved in 1 GiB steps, as Linux's; `nokaslr` (`kaslr`)
- [x] A command channel over serial ([how](docs/architecture/commands.md)); random numbers reseeded each minute
  - [x] 1. A base generator and its generation, each core rekeyed from it on use; reseeded on Linux's schedule (`random-reseed`)
  - [x] 2. COM1's receive interrupt, lines, the command table and its setting; the runner's `--serial-when`, a boot test (`serial-commands`)

**Waiting for the user's word,** outside the order:
- [ ] Later, when the user wants (Dec 1 2026): the dev PC from the stick; BitLocker's key checked before Secure Boot goes off

**Milestone:** a clock and a counter per core, every thread running, in QEMU, on the test laptop (4); on the dev PC (16) when the user wants. ✔ (every core on its own clock and timer in QEMU, 4 cores booted on the test laptop on both the APIC deadline timer and the HPET shared timer, checked by the user Dec 4 2026 from photos; the dev PC waits for the user)

## Phase 4: Processes and system calls ← current

- [x] A hook blocks `make`'s output cut short or searched for `error` without its colon (`docs/MISTAKES.md`) (`make-output-hook`)
- [x] A hook blocks any heredoc writing or feeding Python, not only one holding a backslash (`docs/MISTAKES.md`, at 3) (`heredoc-hook`)
- [x] Threads, context switches, the scheduler: Linux's EEVDF, no tick, full preemption ([plan](docs/research/SCHEDULER.md))
  - [x] 1. Threads and the switch: guarded stacks, a new thread's frame, `current`, an idle thread a core, yields (`sched-threads`)
  - [x] 2. EEVDF's queue, pure: weights, V, eligibility, the augmented tree, placement, delayed dequeue (`sched-eevdf`)
  - [x] 3. The scheduler on a core: the slice's timer only under contention, the preemption count, preempting on return (`sched-core`)
  - [x] 4. Sleeping and waking: wait queues, `on_cpu`, wakes across cores by a wake list and IPI, wake-up preemption (`sched-wake`)
    - [x] 1. Built and unit-tested, 32 plants caught; `boot-wake-test` passes 29 boots in 30 (`sched-wake`)
    - [x] 2. The stall: the spinlock's slow path raised the preemption count twice; fixed, 360 boots clean (`sched-wake`)
    - [x] 3. A thread made for another core takes a stack from that core's cache, unguarded: the maker's own, as Linux's (`sched-wake`)
  - [x] 5. Several cores: the cache each shares, placement on wake (a whole idle core first), a pull before idling, exits
    - [x] 1. The cache each core shares, by CPUID (Intel's leaf 4, AMD's 0x8000001D), and its threads' siblings (`sched-cores`)
    - [x] 2. Placement on wake, Linux's `select_idle_sibling` and `wake_wide`: the thread moved with its lag (`sched-cores`)
    - [x] 3. A pull before idling, Linux's `sched_balance_newidle`: both queues locked in order, bounded by its measured cost (`sched-cores`)
    - [x] 4. An overloaded core kicks an idle one to pull, a whole idle core first, Linux's `nohz_balancer_kick` (`sched-cores`)
    - [x] 5. A thread's reference count, Linux's `get_task_struct`: a waker never touches a freed thread (`sched-cores`)
  - [x] 6. The base slice a setting; a stress test of threads sleeping and waking on every core
    - [x] 1. `sched_base_slice_ns=`, as Linux's debugfs `base_slice_ns`: used as given, 100 us to 100 ms (`sched-stress`)
    - [x] 2. Linux's hackbench (`perf bench sched messaging`): senders and receivers through mailboxes (`sched-stress`)
- [x] The heredoc hook's pattern sees a heredoc with an empty body, or none closed (`docs/MISTAKES.md`) (`heredoc-empty`)
- [x] The plant script in `tools/`: unused names as warnings, restores retried and checked (`docs/MISTAKES.md`, at 37) (`plant-tool`)
- [x] The visible runner pinned to all cores but 2, so the user's own programs (a call) always have cores free (`suite-pinned`)
- [x] Linux's PELT load averages: the balance weighs them (stages below) (`docs/research/PELT.md`)
  - [x] 1. PELT's arithmetic, pure: the decay, the sums and averages over time, a queue's averages read as of now (`pelt-math`)
  - [x] 2. Each thread's and queue's averages kept: queued, dequeued, switched, moved, new; util_est; read through a seqcount (`pelt-track`)
  - [x] 3. Placement and the balance weigh PELT's load, util and runnable, as Linux's `cpu_load`, `cpu_util` (`pelt-balance`)
- [x] User mode, the `syscall` entry, Linux's numbers and error codes; unknown calls logged ([plan](docs/research/USER_MODE.md))
  - [x] 1. Address spaces: the kernel half's top entries made at boot and copied; CR3 switched, kernel threads borrow (`user-mode`)
  - [x] 2. In and out: the MSRs, the entry, `sysret` under Linux's checks else `iret`, RSP0, the table, `exit` (`user-mode`)
  - [x] 3. From user mode: `swapgs` and LFENCE, the IST's GS saved and set, faults end the thread by signal (`user-mode`)
  - [x] 4. The vector registers: an XSAVE area a user thread, saved at a switch, loaded on return unless held (`user-mode`)
- [x] ELF loading, the initial stack Linux builds (arguments, environment, auxiliary vector) ([plan](docs/research/ELF.md))
  - [x] 1. The headers checked as untrusted input into a plan of segments, Linux's errors, pure (`elf-check`)
  - [x] 2. The initial stack built in a buffer: strings, AT_RANDOM, the auxiliary vector in Linux's order (`elf-stack`)
  - [x] 3. Segments copied into a new space, bss, random bases, Linux's registers; a boot test (`elf-load`)
- [x] `write` to the console until files exist, `exit_group`: a static "hello world" built by Clang runs
  - [x] 1. Copies from user memory: Linux's `access_ok`, STAC and CLAC, an exception table for faults in the copy (`user-copy`)
  - [x] 2. `write` to fds 0, 1 and 2 (init's console), `exit_group`, a hello world built by Clang; a boot test (`hello`)
- [x] The stack grown on fault up to its limit, as Linux's `VM_GROWSDOWN`; anonymous pages on first touch ([plan](docs/research/FAULTS.md))
  - [x] 1. Regions: a space's areas in a red-black tree, Linux's `find_vma`, overlaps refused; exec records its own (`regions`)
  - [x] 2. The fault: rights checked as `access_error`, the zero page on reads, a page on writes, the stack grown; exec lazy (`fault`)
  - [x] 3. Linux's `mmap_lock`: a sleeping reader-writer lock, the fault run with interrupts on (`mmap-lock`)
- [x] `brk`, `mmap` (anonymous), `arch_prctl`, each lazy; regions' largest gap for mmap's search, `max_map_count`
  - [x] 1. Regions: each node's largest gap and its search, neighbours merged, a range unmapped, tables freed, `max_map_count` (`unmap`)
  - [x] 2. `mmap` and `munmap`: Linux's flags, the top-down search and its fallback, `MAP_FIXED`, the overcommit guess; a boot test (`mmap`)
  - [x] 3. `brk`: grown and shrunk as Linux's, the guard gap kept; a boot test (`brk`)
  - [x] 4. `arch_prctl`: FS and GS bases a thread, kept over switches; FSGSBASE and `AT_HWCAP2`'s bit; a boot test (`arch-prctl`)
- [x] `mprotect`, `madvise` (`MADV_DONTNEED`, `MADV_FREE`), `mremap`: what memory allocators call ([plan](docs/research/MPROTECT.md))
  - [x] 1. `mprotect`: regions cut and merged, `PROT_NONE` pages kept as Linux's inverted entries; a boot test (`mprotect`)
  - [x] 2. `madvise`: pages dropped, populated, the advice kept as region flags; a boot test (`madvise`)
  - [x] 3. `mremap`: shrunk, grown in place or moved by page-table entries, whole tables where aligned; a boot test (`mremap`)
- [x] Mistakes split in two, as Caracal's: those that can still happen, and those something automatic stops (`mremap`)
- [x] What musl and glibc call as they start, so ordinary static programs run unchanged ([plan](docs/research/LIBC_START.md))
  - [x] 1. `writev`, `getrandom`, `set_robust_list`; a musl and a glibc hello world run unchanged; a boot test (`libc-hello`)
    - [x] glibc's hello world built by anyone: a script fetches Debian's glibc and links it (`glibc-fetch`)
  - [x] 2. Processes and IDs: `struct Process`, the ID tree; `getpid`, `gettid`, `set_tid_address` ([plan](docs/research/PROCESSES.md), `processes`)
  - [x] 3. Limits: `prlimit64`, `getrlimit`, `setrlimit`; `RLIMIT_AS`, `RLIMIT_DATA` and `RLIMIT_STACK` enforced (`limits`)
  - [x] 4. `rseq`: the CPU's number in user memory, a critical section restarted when preempted ([plan](docs/research/RSEQ.md), `rseq`)
- [x] A hook blocks Python left waiting at its prompt, and `sed -i` by line number (`hooks-python-sed`)
- [x] KPTI on CPUs with Meltdown (the test laptop's): a user page table a process ([plan](docs/research/KPTI.md))
  - [x] 1. The second table: the CPU check, `pti=`, each core's entry area (Linux's trampoline stack), not used yet (`kpti-tables`)
  - [x] 2. The switch on every entry and exit, the NMI's and IST's too; no-execute on the kernel's table's user half (`kpti-switch`)
  - [x] 3. PCID per address space, so a switch keeps the TLB ([how](docs/architecture/pcid.md)) (`kpti-pcid`)
- [x] Speculation defences chosen per CPU, as Linux's defaults ([plan](docs/research/SPECULATION.md))
  - [x] 1. The choice: the CPU's flaws, Linux's lists and settings, a defence for each ([how](docs/architecture/speculation.md), `speculation-choice`)
  - [x] 2. Code patched at boot: first the swapgs LFENCE, CLAC, STAC ([how](docs/architecture/code-patching.md), `code-patching`)
    - [x] The direct map's view of the kernel's code and read-only data made read-only, as Linux (`code-patching`)
  - [x] 3. VERW on the ways to user mode and before idling (MDS, MMIO Stale Data, TSA); SRBDS's and GDS's MSR switch (`verw`)
  - [x] 4. Spectre v2 in the kernel, in four parts, a branch each
    - [x] Automatic and enhanced IBRS, BHI's bit and loop, the return predictor filled at a switch (`branch-switches`)
    - [x] IBRS at every entry and exit, NMIs and the IST's too: Intel before enhanced IBRS (`ibrs-entry`)
    - [x] Retpolines: 717 places, listed by the linker, patched at boot ([how](docs/architecture/retpolines.md), `retpolines`)
    - [x] ITS: indirect jumps and returns kept out of a cache line's first half; the returns' places listed (`its`)
  - [x] 5. Returns on AMD, in two parts, a branch each
    - [x] Safe RET on Zen 3 and 4, the interrupt fix-up ([how](docs/architecture/safe-return.md), `safe-ret`)
    - [x] Zen 1 and 2: their safe RET, Retbleed's untraining, IBPB at entry, STIBP always on (`zen2-returns`)
  - [x] 6. Between programs: IBPB, STIBP and store bypass, by `prctl` ([how](docs/architecture/between-programs.md), `between-programs`)
- [x] A hook blocks `cat` without a file, which waits for typing (`docs/MISTAKES_FIXED.md`, at 3) (`cat-hook`)
- [x] The vDSO and `AT_SYSINFO_EHDR`: the clock read without a system call ([plan](docs/research/VDSO.md))
  - [x] 1. The clocks by system call, the date from the battery clock ([how](docs/architecture/clock-calls.md), `clock-calls`)
  - [x] 2. The vDSO: the library, its pages in every program, the clock's functions ([how](docs/architecture/vdso.md), `vdso`)
  - [x] 3. `getcpu` and `getrandom` in it; `getcpu` by system call (`vdso-random`)
- [x] A hook asks the user before a boot while Overwatch runs (`docs/MISTAKES_FIXED.md`, at 3) (`overwatch-hook`)
- [x] User and system time counted apart, as Linux's `utime` and `stime`, measured at each way into the kernel and out
  - [x] 1. The split, `times`, the other two CPU clocks ([how](docs/architecture/clock-calls.md), `cpu-time`)
  - [x] 2. `getrusage`: page faults, thread switches and peak memory counted ([how](docs/architecture/clock-calls.md), `getrusage`)
- [x] No boot test fails on a busy PC: none asks how fast, waits end only a hang ([how](docs/architecture/boot-tests.md), `busy-proof-boots`)
- [x] A space's pages freed at its last thread's exit, lazy cores sent off: Linux's `mm_users`, `mm_count`, `mm_cpumask` ([how](docs/architecture/address-spaces.md), `mm-users`)
- [x] With `mm_cpumask`: lazy cores flushed before an unmap frees tables, as Linux's `freed_tables` ([how](docs/architecture/address-spaces.md), `freed-tables`)
- [x] `mlock`, `munlock`: `VM_LOCKED` regions and `locked_vm`, `MAP_LOCKED` marking its region ([mmap](docs/architecture/mmap.md))
  - [x] 1. `mlock`, `mlock2`, `munlock`; `locked_vm` counted with the regions; madvise, mprotect, mremap as Linux (`mlock`)
  - [x] 2. `mlockall`, `munlockall`: `MCL_FUTURE`'s default flags for `mmap` and `brk` (`mlockall`)
- [x] `test-elf-skip=`: programs left out on purpose, so `test-elf` runs on a real machine (`test-elf-skip`)
- [ ] `clock_check`'s memory counts (checks 21, 23) fail about 1 boot in 3 with glibc's program: find the cause, fix it
- [ ] Transparent huge pages: anonymous mappings of 2 MiB multiples aligned to 2 MiB and given 2 MiB pages, as Linux 6.12
- [ ] The huge page pool (`vm.nr_hugepages`) for `MAP_HUGETLB`; 1 GiB pages where the CPU has them
- [ ] `vm.overcommit_memory`'s modes 1 and 2, the committed pages counted (Linux's `vm_committed_as`, `Committed_AS`)
- [ ] `arch_prctl`'s other options: `ARCH_GET_CPUID`, `ARCH_SET_CPUID` by CPUID faulting, `ARCH_GET_XCOMP_SUPP`
- [ ] Linux's OOM killer, its victim chosen by `oom_score`; a fault out of memory kills its own thread until then
- [ ] Protection keys (PKRU in XCR0, `pkey_alloc`, `pkey_mprotect`); AMX's `arch_prctl` permission, XFD, where a CPU has it
- [ ] Interrupt time kept out of the threads' clock and PELT (Linux's `IRQ_TIME_ACCOUNTING`, `avg_irq`)
- [ ] With PELT: a new thread on the idlest core (Linux's fork placement), the idle scan bounded by the cache's use (`SIS_UTIL`)
- [ ] Busy cores' own periodic balance (Linux's `CPU_NOT_IDLE`), its interval times the busy factor, at the slice's expiry
- [ ] Active balance: a running thread moved by a per-core stopper thread; the kick when 2+ cores in a cache are busy
- [ ] A delayed thread moved when a balance moves load, as Linux's `can_migrate_task` (`migrate_load`), kept delayed
- [ ] With process IDs: a thread's last free after an RCU grace period, Linux's `delayed_put_task_struct`, for lookups
- [ ] Sleeping with a timeout, Linux's `schedule_timeout`: a timer a sleeping thread, woken by whichever comes first
- [ ] Kernel worker threads, as Linux's workqueues: the random reseed (~70 us of RDSEED) leaves the timer's interrupt
- [ ] FRED's entry where the CPU has it, kernel and user halves (no nested-NMI frames); tested in Bochs 3.1, not QEMU
- [ ] Linux's real-time classes (FIFO, RR), `sched_setscheduler` and `sched_setattr`, the fair server ([plan](docs/research/SCHEDULER.md))
- [ ] With `mlock`: `RLIMIT_MEMLOCK` enforced; with the real-time classes: `RLIMIT_NICE`, `RLIMIT_RTPRIO`, `RLIMIT_RTTIME`
- [ ] Separate slab caches for sizes user space picks ([plan](docs/research/MEMORY.md))
- [ ] Machine checks in user code and in copies from it: Linux's SIGBUS, the page taken off (`kill_me_maybe`, `copy_mc`)
- [ ] MSR reads that may fault, by the exception table (`rdmsr_safe`): AMD's pre-Zen threshold blocks past MISC0, SYSCFG
- [ ] CR4's SMEP, SMAP and UMIP pinned, as Linux's `cr4_pinned_bits`, once user code could reach a write to CR4

**Waiting for the user's word,** outside the order:
- [ ] On the laptop: PCID's first real run, a call timed with and without it, then with global entry code (`call_cost`)
- [ ] CPU microcode loaded at boot, as Linux's early loader; the files are Intel's and AMD's, so the user's go first

**Milestone:** a static Linux "hello world" runs unchanged, and one in Caracal ([apps](docs/research/APPS.md)).

## Phase 5: Files

- [ ] Linux's watermarks and background reclaim (kswapd); each core's page cache tuned between its low and an eighth
- [ ] With reclaim: `MADV_FREE` lazy as Linux's, its pages dropped only when memory runs short; freed at once until then
- [ ] The VFS: paths, mounts, open files; an initramfs (cpio), tmpfs
- [ ] Program files' pages mapped from the page cache, copied on write, as FreeBSD and Asterinas, once files exist
- [ ] hugetlbfs, the huge page pool's file system
- [ ] `/dev` (console, null, zero), `/proc` basics
- [ ] Cores offline and back online (`/sys`'s `online`): Linux's play_dead, our trampoline again, CMCI's banks re-claimed
- [ ] Pipes, `fork`, `execve`, `wait4`, signals at their simplest
- [ ] With `fork`: shared anonymous memory as Linux's shmem; until then `MAP_SHARED` anonymous behaves as private
- [ ] With `fork`: shared memory held by an object, so `MADV_DONTNEED` unmaps its pages and loses nothing
- [ ] With it: `mremap` duplicating a shared mapping, `MREMAP_DONTUNMAP` of one, `SIGBUS` past its object's end
- [ ] With `fork` and `execve`: speculation wishes inherited, `PR_SPEC_DISABLE_NOEXEC`'s ended by a new program
- [ ] With files and `fork`: `RLIMIT_NOFILE`, `RLIMIT_FSIZE` and `RLIMIT_NPROC` enforced
- [ ] With signals: `mmap_lock`'s waits killable, as Linux's `mmap_read_lock_killable`
- [ ] With signals: an `iretq` to a program that faults ends the program, as Linux's `fixup_bad_iret`

**Milestone:** a static busybox shell.

## Phase 6: Input

- [ ] uACPI in full, pinned in `external/`, boxed in `src/acpi/`: AML, `_PIC`, the SCI; moved here from phase 3 ([plan](docs/research/ACPI.md))
- [ ] With uACPI: each core's frequency chosen from PELT's averages ([plan](docs/research/PELT.md))
- [ ] Idle in MWAIT and deeper C-states (`_CST`, Intel's tables); wakes without an IPI ([plan](docs/research/SCHEDULER.md))
- [ ] With deeper C-states: IBRS at entry turned off while a core sleeps in C6 or deeper, as Linux's `intel_idle_ibrs`
- [ ] PCI enumeration (ECAM), MSI-X
- [ ] PS/2 keyboard in QEMU
- [ ] xHCI, USB enumeration, HID keyboard and mouse
- [ ] The `add-driver` skill: the plug-in table, its registration, QEMU's device first
- [ ] Linux's input pool: interrupt and input timings hashed by BLAKE2s, mixed into each reseed with RDSEED

**Milestone:** typing into the shell on the real PC.

## Phase 7: Storage

- [ ] The disk allow list by serial number (a git-ignored file), enforced in the block layer
- [ ] Block devices as plug-ins; virtio-blk, then NVMe
- [ ] USB mass storage, so ClowderOS can keep its files on its own USB stick or SSD
- [ ] ext4 read-only, then writing (checksums, the journal)

**Milestone:** an ext4 image mounted; the real drives readable, never writable.

## Phase 8: Linux programs

- [ ] `mmap` of files, `futex`, threads by `clone`, full signals; `AT_MINSIGSTKSZ` from the signal frame's size
- [ ] With `clone` and `fork`: `rseq` reset for a thread sharing its space, inherited by `fork`; `mm_cid`; `membarrier`
- [ ] With `clone`: `rseq`'s time slice extension, 5 us more for a lock's holder; `rseq_slice_yield`, its `prctl`
- [ ] With signals and `execve`: a signal inside an `rseq` section aborts it; a new program starts unregistered
- [ ] With signals: `l1d_flush=on` and `PR_SPEC_L1D_FLUSH`, SIGBUS on a core with two threads
- [ ] With seccomp: speculation wishes forced on under `spectre_v2_user=seccomp`, `spec_store_bypass_disable=seccomp`
- [ ] With `clone` and `futex`: `set_tid_address`'s word zeroed at exit, a waiter woken, if others use the space
- [ ] With `futex`: the robust list walked at a thread's exit, its locks marked `FUTEX_OWNER_DIED`
- [ ] With `futex`: the vDSO's `__vdso_futex_robust_list64_try_unlock`, the kernel finishing one it interrupts
- [ ] With `clone`: a process's CPU time the sum of its threads', the exited ones' kept
- [ ] With `clone`, `fork` and `wait4`: `getrusage` and `times` sum a process's threads, and its children's once waited for
- [ ] With `clone`: a fault's changed entry flushed on the other cores running the space (`flush_tlb_mm_range`)
- [ ] With `clone`: two faults on one page under the read lock, the entry checked again under Linux's page-table lock
- [ ] With `clone`: that page-table lock around `madvise`'s drop too, which clears entries under the read lock
- [ ] With `clone`, measured first: a writer spins on `mmap_lock` while its owner runs (Linux's `rwsem_optimistic_spin`)
- [ ] Regions in a maple tree, faults under per-region locks and RCU (Linux 6.4), once threads share a space ([plan](docs/research/FAULTS.md))
- [ ] With per-region locks: a space's `heldPages` a counter a core, as Linux's `rss_stat`
- [ ] Credentials: users, groups and capabilities, `setuid` and its kin; every program is root until then
- [ ] With credentials: capabilities, `CAP_SYS_RAWIO` mapping below `mmap_min_addr`, `CAP_IPC_LOCK` past `RLIMIT_MEMLOCK`
- [ ] With credentials: the clock set (`clock_settime`, `settimeofday`, `adjtimex`), time zone and TAI offset with it
- [ ] The limits left (CPU time, core dumps, pending signals, message queues), each enforced with what it limits
- [ ] glibc's dynamic loader and a distribution's packages
- [ ] With it: `PT_INTERP`'s loader loaded at Linux's base, `AT_BASE`
- [ ] LTP and gVisor's suites booted in QEMU, with a checked-in list of expected failures
- [ ] The `add-syscall` skill: Linux's number, its man page's behaviour, an LTP test, the expected-failures list

**Milestone:** bash and python from a distribution; LTP and gVisor pass rates tracked.

## Phase 9: Network

- [ ] Network devices as plug-ins; virtio-net, then the RTL8125
- [ ] Our TCP/IP stack: Ethernet, ARP, IPv4, UDP, TCP, DHCP; IPv6 later
- [ ] Sockets: `socket`, `connect`, `poll`; DNS through the user-space resolver

**Milestone:** `curl` fetches an HTTPS page.

## Phase 10: Desktop

- [ ] Unix sockets passing file descriptors, `epoll`, `eventfd`, `timerfd`, `signalfd`, `memfd`
- [ ] evdev (`/dev/input`), a udev-style device list
- [ ] Our DRM core on the firmware framebuffer (dumb buffers, modesetting)
- [ ] Weston first, as a check of the kernel's side; then our own compositor in C
- [ ] Caracal apps' windows over Wayland, spoken directly; research Caracal calling C ([apps](docs/research/APPS.md))

**Milestone:** a terminal window on our own desktop.

## Phase 11: The GPU

- [ ] PCIe for the GPU, DMA mapping, the IOMMU (AMD-Vi)
- [ ] NVIDIA's open module behind our glue at its `os_*`/`nv_*` seam; the GSP boots
- [ ] `/dev/nvidiactl`, `/dev/nvidia0`, `/dev/nvidia-modeset` exactly as Linux's; NVIDIA's own Vulkan driver
- [ ] The DRM core grown for `nvidia-drm`: atomic modesetting, GEM, PRIME, sync objects

**Milestone:** `vkcube` on the RTX 5080, then GameEngine ([plan](docs/research/NVIDIA.md)).

## Phase 12: Sound

- [ ] USB isochronous transfers, USB Audio Class 2
- [ ] HD Audio for the GPU's HDMI and DisplayPort audio
- [ ] The ALSA interface; PipeWire on top
- [ ] A per-device equalizer reading Equalizer APO's config files unchanged: `Preamp`, `Filter`, `GraphicEQ`, `Include`, `Device`

**Milestone:** music through a USB audio device.

## Phase 13: Steam

- [ ] User, mount and PID namespaces, `pivot_root`
- [ ] 32-bit (ia32) system calls
- [ ] Xwayland and D-Bus on our desktop

**Milestone:** Steam logs in; a native Linux game runs ([plan](docs/research/STEAM.md)).

## Phase 14: Proton

- [ ] `futex_waitv`, `/dev/ntsync`
- [ ] Syscall user dispatch
- [ ] `uname`, `/proc` and `/sys` matching Linux's closely

**Milestone:** a DirectX 11 game through Proton, then Overwatch.

## Phase 15: Everyday use

- [ ] A browser (Firefox, Ocelot when ready), video playback
- [ ] A file manager, a settings app, an installer, in Caracal ([apps](docs/research/APPS.md))

**Milestone:** a day of normal use.

## Phase 16: Polish

- [ ] Game mode: the foreground game's threads favoured, background work held back
- [ ] VRR, HDR, 240 Hz modes
- [ ] Sleep and wake (the boot core back through our trampoline, the others as cores back online); updates

**Milestone:** games feel at home.

## Later and optional

- [ ] Our own UEFI boot loader, handing over as Limine does; the kernel's physical address randomised, as Linux's
- [ ] Secure Boot with our own key
- [ ] USB webcams (UVC)
- [ ] With memory nodes (ACPI's SRAT): `getcpu`'s node, by system call and in the vDSO; 0 until then
- [ ] An animated panic cat: the kernel nudged a few times before it falls, frames timed by the clock
