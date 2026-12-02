# The boot hand-over and the boot test

Covers: `src/boot/`, `src/arch/io.h`, `src/arch/qemu.h`, `src/lib/errno.h`, `src/arch/page.h`

What the kernel gets from Limine, and the switch that lets a boot in QEMU end with a pass code. What is checked in the hand-over, and why: `docs/research/BOOT.md`.

## The hand-over

`src/boot/boot.h` is the kernel's whole view of its boot loader, so the loader can be swapped (CLAUDE.md, Decisions). `bootReadHandOver(info)` copies the hand-over into a `struct BootInfo` at once: Limine's answers live in bootloader-reclaimable memory, which the kernel reuses later. `kernelMain` keeps it static, as it is about 94 KB, mostly the symbols' room, and Limine promises only a 64 KB stack.

| Field | Holds |
|---|---|
| `memoryRegions`, `memoryRegionCount` | The memory map, at most `BOOT_MAX_MEMORY_REGIONS` (512) entries, each a base, a length and our own type |
| `directMapOffset` | Where all physical memory is mapped: physical `p` is at `directMapOffset + p` |
| `kernelPhysicalBase`, `kernelVirtualBase` | Where the kernel's image is, in physical and virtual memory |
| `framebuffer`, `hasFramebuffer` | The first screen: its address (a direct-map address), size, pitch (bytes a row) and colour layout (`pixels`: `BOOT_PIXELS_RGB` for Limine's RGB, else `BOOT_PIXELS_OTHER`), and `rotation`, the clockwise turn a panel mounted turned needs (Limine's `upright_rotation`, read only from response revision 2, where it exists; a value the protocol does not name is taken as none, so the picture shows, perhaps turned); none, or one the checks refuse, is no error |
| `rsdpPhysical` | ACPI's RSDP (Limine's RSDP feature), as a physical address: from base revision 4 Limine gives it in its own direct map, and ours holds no ACPI tables (`docs/architecture/acpi.md`); 0 when there is none, or for an address below the direct map, which this revision never gives |
| `commandLine` | The `cmdline:` of its `limine.conf` entry, at most `COMMAND_LINE_SIZE` (2048, Linux's name and size on x86, in `src/lib/command_line.h`) with its end byte, a longer one cut there (`commandLineCut`); empty when there is none |
| `symbols`, `symbolsRefusal` | The kernel's own functions and data, read from its ELF file (Limine's Executable File feature) as untrusted input and copied out of it, into room for `BOOT_MAX_SYMBOLS` (2,048) symbols and `BOOT_SYMBOL_NAMES_SIZE` (32 KiB) of names (`docs/architecture/symbols.md`); no file, or one that is not readable, is no error: `symbolsRefusal` says why, and call stacks keep raw addresses |
| `refusal`, `screenRefusal` | Why, in plain words for the log: the hand-over was refused, or the screen dropped ("memory map not sorted", "rows narrower than the picture", "the loader gave none"); `nullptr` otherwise, cleared at each copy |

It returns 0, or a negative Linux error code (`src/lib/errno.h`, Linux's numbers) when the kernel cannot run on the hand-over, with `refusal` saying which check failed, since a code alone is too coarse (`-EFAULT` covers five). `kernelMain` then panics: `Kernel panic - not syncing: hand-over refused: <refusal> (error <code>)`; a dropped screen is logged as a warning with its reason. Each check records its reason through `bootRefuse(info, error, reason)` (`src/boot/check.h`), so a failing check is one line:

| Code | When |
|---|---|
| `-EOPNOTSUPP` | Limine does not comply with the base revision asked for |
| `-ENODATA` | No memory map, direct map offset or kernel address: Limine leaves a response null when it cannot answer |
| `-E2BIG` | More than 512 memory map entries |
| `-EINVAL`, `-ENOMEM`, `-EFAULT` | The checks below fail |

Limine's memory types map one to one onto ours (`BootMemoryType`); a type Limine adds later becomes reserved, as Linux, FreeBSD and Managarm treat unknown types.

**Two files:** `src/boot/limine.c` holds the requests a real Limine answers and gathers the responses into a `struct LimineAnswers` (`src/boot/limine_copy.h`); `src/boot/limine_copy.c` copies them into `BootInfo`. The copy is built into the Windows test program too, where `tests/boot_copy_test.c` feeds it made-up answers. Only `src/boot/` and that test include Limine's header (the docs check enforces it for `src/`, `docs/architecture/docs-check.md`).

## The checks

The copy ends by calling `bootCheck(info)` (`src/boot/check.h`), so no caller gets an unchecked hand-over. It runs four checks, each its own function, the memory map's first, and returns the first error; the last, the screen's, never refuses (a bad screen is dropped, not a stop). It checks Limine's promises on our own types, so the checks hold for any loader; a broken promise is a loader bug, cheap to find at boot (`docs/research/BOOT.md`). Tested in `tests/boot_check_test.c`.

| Memory map | On failure |
|---|---|
| Empty entries dropped first, as Linux and FreeBSD skip them | |
| Sorted by base; entries may share one | `-EINVAL` |
| No `base + length` past the top of the address space, as Linux | `-EINVAL` |
| Usable and loader-reclaimable entries whole pages (`PAGE_SIZE`, 4096, `src/arch/page.h`) and overlapping no other entry; other types may overlap each other | `-EINVAL` |
| Some usable memory | `-ENOMEM` |

One pass: in a sorted map an entry overlaps an earlier one exactly when it starts before the furthest end so far; usable entries never overlap each other, so the last one's end is theirs.

| Addresses | On failure |
|---|---|
| The kernel at its link address, `KERNEL_VIRTUAL_BASE`: it is not relocatable | `-EFAULT` |
| Its physical base on a page and inside a kernel region (`BOOT_MEMORY_KERNEL_AND_MODULES`): anywhere else its pages could be handed out as free memory | `-EFAULT` |
| The direct map's offset in the top half (`TOP_HALF_START`, `0xffff800000000000` with 4-level paging, `src/arch/page.h`) and on a page | `-EFAULT` |

| Screen (`bootCheckFramebuffer`) | On failure |
|---|---|
| RGB at 32 bits a pixel, a non-null address, a width and a height | `hasFramebuffer` cleared: the kernel runs on without a screen, as Managarm does |
| Each colour 1 to 8 bits, inside the pixel: the console builds pixels from them | Cleared |
| Rows at least `width * 4` bytes; the size `pitch * height`, not `width * height * 4` (Asterinas's slip with padded rows), and its end, each checked before it is computed, so nothing wraps | Cleared |
| The address and the pitch multiples of 4, so every pixel is a whole, aligned 32-bit word (UEFI's always are: a page-aligned base, pitch = pixels a line × 4) | Cleared |

**Requests:** the kernel leaves structures in its image that Limine finds and answers before jumping in (`external/limine-protocol/PROTOCOL.md`). They sit in the sections `.limine_requests`, between a start marker (`.limine_requests_start`) and an end marker (`.limine_requests_end`); `src/arch/kernel.ld` keeps all three (`KEEP`), as nothing in the kernel refers to them and `--gc-sections` would drop them. Each is `volatile`, since Limine writes the responses behind the compiler's back.

**Base revision 6**, the newest; 0 to 5 are deprecated. Limine 12 refuses a revision it does not know, and sets the tag's last value to 0 when it complies.

## The command line

The hand-over keeps the line Limine gives, up to 2047 bytes (Linux's `COMMAND_LINE_SIZE` on x86, 2048 with the end byte). A longer line is cut there, as Linux's `setup_arch` cuts it; Linux says nothing, the kernel warns (`command line cut at 2047 bytes`). How it is read and applied: `docs/architecture/settings.md`. The boot tests' switches (`test-exit`) are settings, `TEST_SETTINGS` in `src/init/main.c`.

## The boot tests

Each boot test in the Makefile's `BOOT_TESTS` has its own folder, `build/<name>/`, whose `limine.conf` adds switches to the kernel's command line, and passes when the kernel ends as wanted and the runner finds the given lines in the serial log (`--want`, `--expect`, `docs/architecture/qemu-runner.md`). Every line but `boot-untrusted-tsc-test`'s starts with `tsc=reliable`, as QEMU's software CPU never says its TSC is invariant (`docs/architecture/time.md`):

| Test | Command line | Passes when |
|---|---|---|
| `boot-test` | `test-exit test-idle` | The pass code, and the log's banner (`[    0.000000] ClowderOS, kernel Whisker <version> (clang `), `Hello!`, `[    0.000000] boot: serial console on COM1 at 115200 baud`, the GDT's and IDT's lines (`docs/architecture/interrupts.md`), `boot: memory map:` and `boot: screen console: 160x50 cells of 8x16` lines, and memory's: the early allocator, the direct map, the kernel's image, the screen mapped, the tables' cost, and `page tables: switched; no-execute, write protection, global pages on`, then the random generator's seeding (`docs/architecture/random.md`), the per-page array's, the loader memory reclaimed, the buddy's (`docs/architecture/memory.md`) and the slab's (`docs/architecture/slab.md`), then the IST's stacks, `mce: CPU 0: 10 banks, polled every 300 s` and no `Machine Check` (`docs/architecture/mce.md`), and the data read-only after init write-protected, then ACPI's lines (`ACPI: RSDP 0x`, `(v02 BOCHS )`, the XSDT, FACP, DSDT, FACS and APIC; no `ACPI BIOS Warning`, no `ACPI: no `), the FADT's `PM-Timer IO Port: 0x608`, the clock's (`tsc: not invariant; trusted, as tsc=reliable says`, `tsc: Detected `, ` MHz TSC, from the PM timer`, three windows of 50 ms; no `CPUID 0x16 names`), the MADT's `Using ACPI (MADT) for SMP configuration information` and `CPU topo: Allowing 1 present CPUs plus 0 hotplug CPUs`, no `MADT refused`, then the interrupts' (`docs/architecture/apic.md`): `8259: moved to vectors 0x30-0x3f, every line masked`, `x2apic enabled`, `APIC: Switched APIC routing to: physical x2apic`, `APIC: self-IPI on vector 0xf6 taken and ended`, then the IOAPIC's registration and COM1 lines, then the timer's (`docs/architecture/time.md`): `APIC: timer: one-shot, divide by 1, `, ` MHz, measured against the TSC`, `timer: lapic on vector 0xec; an event 1 ms ahead fired `, no `TSC deadline timer available` (QEMU's software CPU lacks it), `tsc: Refined TSC clocksource calibration: ` and `test-idle: woken from halt by the timer after 15` (1500 ms and some); no `Spurious`, `APIC: Stale`, `APIC error`, `Unable to reset IRR`, `never came` or `kept the boot's` |
| `boot-xapic-test` | `test-exit nox2apic` | The xAPIC's page instead, as on a CPU without x2APIC or a DMAR opt-out: `APIC: Switched APIC routing to: physical flat`, the self-IPI taken and ended, COM1's IOAPIC line taken; no `x2apic enabled`, no `Spurious` |
| `boot-panic-test` | `test-exit test-panic` | A panic, with Linux's first and last lines, the cat, and a call trace three of the kernel's frames deep, named `runPanicTests`, `kernelMainOnOwnStack` and `kernelMain`, across the move to the kernel's own stack |
| `boot-nested-panic-test` | `test-exit test-panic-in-panic` | A panic, with the nested panic's raw line: a console that panics while the panic prints on it |
| `boot-double-free-test` | `test-exit test-double-free` | A panic: a page from the buddy given back twice, `bad free of the block at <address>, order 0: ` and the reason |
| `boot-double-kfree-test` | `test-exit test-double-kfree` | A panic: a block from `kmalloc` freed twice, `bad kfree of <address>` and `: already free` |
| `boot-panic-screen-test` | `test-panic` | The panic screen, read back: `KERNEL PANIC!` and the call trace's first line in bright red, the reason in white; without `test-exit` the kernel halts, and the runner takes the picture once the end line, written after the panic screen, is on the serial port |
| `boot-settings-test` | `test-exit loglevel=abc console.font=16x32 acpi=rsdt single x=1` | The pass code, Linux's ``Booting kernel: `abc' invalid for parameter `loglevel'`` and its notice of the unknown words `single x=1`, the chosen font: `screen console: 80x25 cells of 16x32`, and `acpi=rsdt` taken: `ACPI: RSDT 0x`, no XSDT line |
| `boot-screen-test` | `test-screen` | The screen, read back from QEMU's picture, shows the banner, `Hello!` in white (the notice level), the screen console's line, memory's stats (the `Memory:` line's start and end, the DMA32 line), an error, a warning and an information line, each in its colour, and a line of æøå ÆØÅ and box drawing; the test runs right after memory starts, so later systems' lines never push the banner off the screen, and the kernel waits after `test-screen: drawn` so the runner can take the picture (`--screen-when`, `--expect-screen`) |
| `boot-screen-large-test` | `test-screen` | The same on a 2560x1440 screen (`--screen`), where the console takes the 16x32 font: `screen console: 160x45 cells of 16x32` |
| `boot-corrupt-link-test` | `test-exit test-corrupt-link` | A panic: a `kmalloc` block's page written over, the last free slot's link with it, `slab corrupt: the free slot at <address>` and `, no free slot of its slab` |
| `boot-bad-vfree-test` | `test-exit test-bad-vfree` | A panic: a buffer from `vmalloc` freed twice, `bad vfree of <address>` and `: not a buffer vmalloc handed out` |
| `boot-invalid-opcode-test` | `test-exit test-invalid-opcode` | A panic: `ud2` caught by the interrupt table, Linux's oops (`Oops: invalid opcode: 0000 [#1]`, RIP in `runPanicTests`, `<0f> 0b` at RIP, the registers), `Fatal exception`, the call stack from `kernelMainOnOwnStack` without `interruptCommon` or `interruptDispatch` (`docs/architecture/interrupts.md`) |
| `boot-stack-overflow-test` | `test-exit test-stack-overflow` | A panic: endless recursion into the boot stack's guard page, a #DF on its IST stack, `BUG: TASK stack guard page was hit at`, `Oops: stack guard page: 0000 [#1]`, RIP in `overflowStack`, `TASK stack guard hit`; without the IST the machine resets |
| `boot-idt-write-test` | `test-exit test-idt-write` | A panic: a write to the interrupt table, where `sidt` says it is, after the boot made it read-only: `#PF: supervisor write access in kernel mode`, `error_code(0x0003) - permissions violation` |
| `boot-write-kern-test`, `boot-write-ro-test` | `test-exit test-fault=WRITE_KERN` or `WRITE_RO` | A panic: a write to the kernel's code or its read-only data, `#PF: supervisor write access in kernel mode`, `error_code(0x0003) - permissions violation`, RIP in `runFaultTest`; never `test-fault: FAIL` |
| `boot-exec-rodata-test`, `boot-exec-stack-test`, `boot-exec-kmalloc-test`, `boot-exec-vmalloc-test` | `test-exit test-fault=EXEC_RODATA`, `EXEC_STACK`, `EXEC_KMALLOC` or `EXEC_VMALLOC` | A panic: a `ret` run from read-only data, the boot stack, a `kmalloc` block or a `vmalloc` buffer, `kernel tried to execute NX-protected page - exploit attempt? (uid: 0)`, `#PF: supervisor instruction fetch in kernel mode`, `error_code(0x0011) - permissions violation`; RIP in `RETURN_CODE` or `bootStack` where a symbol names it; never `test-fault: FAIL` |
| `boot-null-read-test` | `test-exit test-null-read` | A panic: a read of address 0, Linux's three page-fault lines (`BUG: kernel NULL pointer dereference`, `#PF: supervisor read access in kernel mode`, `error_code(0x0000) - not-present page`), CR2 0, `Fatal exception` |
| `boot-stress-test` | `test-exit test-stress init_on_alloc=0` | The allocators' stress test on real pages passed (`docs/architecture/memory.md`): a line for each round's order, 10 to 0 and 10 again, the free pages before and after, the heap round's blocks, and `test-stress: passed`; without zeroing, as zeroing 240 MiB twelve times took 4.3 of its 9.4 s (5.5 s without) |
| `boot-no-random-test` | `test-exit` | On QEMU's plain CPU (`--cpu qemu64`), with neither RDSEED nor RDRAND: a panic, `no random source: the CPU has no working RDSEED or RDRAND` |
| `boot-untrusted-tsc-test` | `test-exit`, without `tsc=reliable` | A panic: QEMU's TSC, never invariant, refused as the clock (the message: `docs/architecture/time.md`) |
| `boot-smp-test` | `test-exit debug` | On 4 CPUs and 4 hotplug slots (`--smp 4,maxcpus=8`): the FADT's debug line `no legacy devices present`, QEMU's MADT as Linux logs it, its debug lines too (`LAPIC (acpi_id[0x03] lapic_id[0x03] enabled)`, the disabled `0x07`, `IOAPIC (id[0x00] address[0xfec00000] gsi_base[0])`), `LAPIC_NMI (acpi_id[0xff] dfl dfl lint[0x1])`, the overrides of IRQ 0 and 9, and `CPU topo: Allowing 4 present CPUs plus 4 hotplug CPUs` (`docs/architecture/acpi.md`) |
| `boot-nmi-test` | `test-exit test-nmi-wait` | The boot waits for an NMI and QEMU's monitor sends one once it says so (`--monitor-when ... nmi`, through LINT1): `Uhhuh. NMI received for unknown reason ` and ` on CPU 0.` (port 0x61's other bits vary under QEMU), `Dazed and confused, but trying to continue`, copied to the log after the NMI returned, and `test-nmi-wait: an NMI taken, the boot goes on` (`docs/architecture/nmi.md`) |
| `boot-nmi-panic-test` | `test-exit test-nmi-wait unknown_nmi_panic` | The same NMI, now a panic: `Kernel panic - not syncing: NMI: Not continuing`; no `Dazed and confused` |
| `boot-nested-nmi-test` | `test-exit test-nested-nmi` | An NMI sent to the boot core whose handler sends a second and runs an IRET, which lets the second in at once, nested: it must run after the first, never inside it (`test-nested-nmi: a second NMI came inside the first and ran after it, never inside`); no `Uhhuh` |
| `boot-mce-poll-test` | `test-exit test-mce-wait mce.check_interval=1` | A corrected error QEMU's monitor puts in bank 1 once the boot waits: the poll, each second, logs Linux's lines (no mcelog hint on QEMU's AMD CPU), and the boot goes on. Its commands and expected lines: the `Makefile`; the lines' meaning: `mce.md` |
| `boot-mce-panic-test` | `test-exit test-mce-wait` | An uncorrected error with PCC raises an #MC: Linux's record with the RIP line, why, then `Fatal local machine check` |
| `boot-mce-twice-test` | `test-exit test-mce-twice` | Two deferred errors in a row, each an #MC: QEMU shuts the core down on one while MCIP is set, so surviving both proves the handler cleared it |
| `boot-mce-intel-test` | `test-exit test-mce-wait mce.check_interval=0` | On a Skylake (`--cpu`), an action-optional error: Intel's broadcast #MC survives, and irq work prints its record and the mcelog hint |
| `boot-cpu-max-test` | `test-exit` | On QEMU's fullest CPU (`--cpu max`), with what its default lacks: `pages up to 1 GiB`, and `SMEP, SMAP, UMIP` among what the switch turned on |

- **`test-exit`:** `kernelMain` ends QEMU through its `isa-debug-exit` (`src/arch/qemu.h`): the pass code `0x10`, which QEMU turns into its exit status `0x21`, once the serial and screen consoles started (`docs/architecture/log.md`), so the hand-over passed its checks and kept its screen (QEMU always has both, so a lost one there is a check refusing a good one); a panic, `0x30`. Without it, nothing is written: on a real PC, port `0x501` may belong to another device. Only the boot tests' folders have it (`docs/architecture/external.md`).
- **`test-panic`** panics from a function of its own, kept out of line, so the call trace must show two frames; **`test-panic-in-panic`** first adds a console that panics on any panic line; **`test-double-free`** frees a page from the buddy twice; **`test-double-kfree`** a block from `kmalloc`, a second one keeping its slab; **`test-bad-vfree`** a buffer from `vmalloc`; **`test-stress`** runs `mm/memory_stress.h`, panicking with what it found. **`test-idle`** ends the boot in the idle loop, halted with interrupts on, and exits once a timer event 1.5 s on wakes it: past the clock's refinement at 1 s, and proof the timer wakes a halted core.
- **`test-fault=<case>`** runs one of Linux's lkdtm cases by its name (its perms.c, as its `lkdtm.cpoint_type=` takes them), each logging `test-fault: attempting bad write at` or `bad execution at` and the address first. A write puts back the byte it read; a run writes x86's `ret` (`0xc3`) and calls it. A protection missing, the case returns, logs `test-fault: FAIL`, and the boot passes, which its test refuses. The boot stack lies in the image's data, so `EXEC_STACK` covers lkdtm's `EXEC_DATA`; the data read-only after init is `boot-idt-write-test`'s. lkdtm's user-space cases wait for user mode.

Port I/O is `portWriteByte` and `portReadByte` in `src/arch/io.h`: x86's `outb` and `inb`, inline. The unit tests swap in `tests/fake/arch/io.h` (`docs/architecture/tests.md`).

The device answers a two-byte range, `0x501` and `0x502` (its default size), so a write to `0x502` also ends QEMU.

## Cost

At boot, one scan of the command line; nothing after.
