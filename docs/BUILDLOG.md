# Build log

When each roadmap item was built, why, what was measured, and what was tried and dropped, grouped by phase. Numbers are as measured then.

When a roadmap item is ticked off, add its story here in the same branch (at most 10 bullets a branch).

**Parts:** each at most 30 KB; when this file would pass its budget, a finished phase moves to its own part, or a long phase's first steps to a part of their own.

| Part | Holds |
|---|---|
| [docs/buildlog/phase-0.md](buildlog/phase-0.md) | The planning, and phase 0: foundations |
| [docs/buildlog/phase-1-part-1.md](buildlog/phase-1-part-1.md) | Phase 1 to logging: the docs checks, the boot hand-over, the log and the panic |
| [docs/buildlog/phase-1-part-2.md](buildlog/phase-1-part-2.md) | Phase 1 from the console on: the screen console, the settings, the symbols, the banner, the review |
| [docs/buildlog/phase-2-part-1.md](buildlog/phase-2-part-1.md) | Phase 2 to the buddy's caches: the research, the mem functions, the page tables, the per-page array, the buddy |
| [docs/buildlog/phase-2-part-2.md](buildlog/phase-2-part-2.md) | Phase 2 from the slab on: the slab, random numbers, vmalloc, the stats, the stress tests, the review |
| This file | Phase 3 |

---

## Phase 3: Interrupts, time, cores

### `test-after-merge-rule` (Dec 1, 2026)

- The suite on `main` after a merge now runs only when `main` moved while the branch was open (the user's go, after asking whether it ever helps). With `main` unmoved, the merge holds the branch's files exactly: close-phase-2's branch and merge had the same tree, `e8baba2`, so the run repeated the branch's.
- The rule's old reason, a hook test passing only on feature branches (phase 0), went when that test got a fake `git`; no test reads the real branch now.
- The merge steps, spread over CLAUDE.md rule 12, two lines of the working rule and habit, became the `merge-branch` skill (the user's go: a procedure is a skill), with the two snags of Dec 1: `git branch -d` refusing when GitHub's copy is behind, and a branch never pushed having nothing to delete there.

### `usb-stick-rule` (Dec 1, 2026)

- The user's rule, before the first stick is made: Claude writes to no disk; only the user's own command writes, and only to the USB stick named by its serial. In CLAUDE.md rule 3; the plan enforcing it (no administrator rights for Claude, a hook refusing disk commands, the script's checks) waits for the user's go. The user turned the test laptop's Secure Boot off the same day.
- Rule 2 shortened to make room: slow runs and the window's wait are said in the working rule and the `drive-qemu` skill.

### `disk-write-hook` (Dec 1, 2026)

- Rule 3's guard, the USB stick step's first stage: the commands hook blocks every way Claude could write a disk, a partition or a boot setting, so the rule is checked, not remembered. Blocking too much is the safe failure; a harmless command blocked is told to the user and the list changed.
- Whole programs are blocked, `fsutil` and `chkdsk` too, though they have read-only uses: guessing which flags write is where a miss would hide. Claude reads disks with `Get-Disk`, `Get-Partition`, `Get-Volume`.
- Writers hide inside quotes (`powershell -Command "Clear-Disk 2"`), so a launcher's text is split into words, quotes included; raw drive paths are matched anywhere in the line, heredoc bodies too, and Git Bash's `/dev/sda` included, since MSYS2 maps it to a real disk.
- It caught its first command at once: this entry, appended by a heredoc naming `/dev/sda`. Kept strict; docs naming raw drives are written with Edit.
- Not a sandbox: a script Claude writes could call a writer. The second layer is Windows itself: Claude has no administrator rights, and every disk writer needs them.
- Tests: 27 writers, 12 hidden ones, 14 readers and mentions that pass, an end-to-end block. Four planted bugs (diskpart dropped, no launcher scan, no raw paths, no cmdlets) each failed 1-3 tests.

### `usb-stick-checks` (Dec 1, 2026)

- The stick script's checks, before it writes anything: the serial from a git-ignored file names exactly one disk, on USB, not Windows' boot or system disk, 2 GiB to 256 GB, no BitLocker. The stick is a 32 GB one (28.6 GiB), a Windows install stick before; the user chose to wipe it and start clean.
- In Python, not PowerShell: the checks are a plain function tested in `make test` like the other tools; Pester as shipped with Windows dates from 2016 and would be a second framework. PowerShell only reads the disks, as JSON.
- On the dev PC (read by hand, BitLocker's part left out as it needs administrator rights): the Windows NVMe refused on three counts, the other NVMe on two, the sound card's 0 GB USB "disk" on its size; the stick passes.
- Eight planted bugs, one a check, each failed 1-2 tests. A missed one first: accepting the placeholder still refused, as no disk matched, but with a wrong message; the test now checks the message names the file to fill in.

### `usb-stick-write` (Dec 1, 2026)

- The writing: after the word `yes`, one PowerShell script re-checks the disk by serial (Windows may renumber disks meanwhile), clears it, makes it GPT with one 1 GiB FAT32 partition; the boot folder is copied, flushed and read back by SHA-256.
- The partition type: the EFI system partition's is set last, as Windows gives no letter to one. Whether the UEFI specification needs it on a stick is unchecked: its site answered 403, and the guides found say only that firmware looks for `\EFI\BOOT\BOOTX64.EFI` on a FAT file system. A refusal leaves basic data, said aloud.
- The user's first run stopped after the erase: `Clear-Disk` left the MBR stick initialized as MBR, not raw as assumed, and `Initialize-Disk` refused. Each style is now made GPT its own way (raw initialized, MBR converted by `Set-Disk`, GPT kept), so the run repeats from where it stopped.
- The second run wrote the stick: GPT, one 1024 MiB FAT32 partition labelled `CLOWDEROS`; Windows accepted the EFI type and even kept the letter. Read back by Claude afterwards: the three boot files identical to `build/boot`, beside Windows' own `System Volume Information`.
- Not run by Claude: the hook blocks it, and only its parts are tested. Both PowerShell scripts read by PowerShell's parser without running; thirteen planted bugs across the checks and the writing each failed a test.
- The step's last stage, by the user (Dec 1 2026): the test laptop's disk holds nothing that matters, BitLocker is off, Secure Boot off. The stick and the laptop are ready for the first real boot.

### `first-real-boot` (Dec 1, 2026)

- Whisker's first boot on real hardware, the test laptop (Intel Kaby Lake, 2 cores, 4 threads, 8 GB) from the stick, at the first try: every boot line to `ioUnmap`'s check, then the halt; no panic, no reset. Read from the user's photos of the screen; no code changed.
- No serial port: the loopback check found none, warned `no serial console on COM1 (error -19)` (`ENODEV`) in yellow, and the screen carried the log alone.
- The screen: 1920x1080 at 32 bits a pixel, 240x67 cells of 8x16, as Linux's rule picks for 1920x1080 (`docs/architecture/console.md`).
- The firmware's memory map: 47 regions (QEMU's: a handful), 7901 MiB usable; the direct map 7973 MiB in pages up to 1 GiB; the page array 127680 KiB; 68712 KiB of loader memory reclaimed; the buddy 7843 MiB free, 2016 MiB of it below 4 GiB; `Memory: 8031528K/8164504K available`.
- The CPU: SMEP and SMAP on, no UMIP (Kaby Lake has none), each checked by CPUID before use; ChaCha20 seeded from RDSEED and RDRAND.
- Every time stamp `0.000000`: no clock yet, this phase's work (the invariant TSC, the APIC timer).

### `gdt-tss` (Dec 1, 2026)

- Research first, for the whole step: `docs/research/INTERRUPTS.md`, from Linux's source, FreeBSD, OpenBSD, Managarm, Asterinas, Haiku, the Intel SDM (Sept 2026: interrupts are its chapter 7 now) and AMD's APM. All six kernels use interrupt gates and assembly stubs; four of six give #DF its own IST stack, Asterinas none.
- Our own GDT, as Limine's lies in reclaimable memory and has no TSS, so no IST. Linux's layout to the entry, not FreeBSD's or Managarm's: user programs see the selectors (`0x33`, `0x2b`, `0x23`).
- The descriptors built from Linux's flags by one function; the tests check Linux's values, which Asterinas writes out too, so two sources agree.
- Loaded first in `kernelMain`, CS reloaded by `lretq`; `boot-test` checks the line, `boot-cpu-max-test` boots with it too.
- Six tests; four planted bugs (the flag bits shifted, the TSS base's high half off by a bit, the I/O map's base one short, the accessed bit dropped) each failed one.

### `idt-stubs` (Dec 1, 2026)

- The kernel's first assembly, `arch/interrupt_stubs.S`: 256 stubs from one `.rept`, each 16 bytes, a common path to one C function. A `.S` rule for both builds; the assembly builds into the Windows tests too, which read the stubs' machine code, so the error-code choice is tested on the bytes the CPU runs.
- The error-code list is the manuals' (8, 10-14, 17, 21, 29, 30), not Linux's mask, which leaves out 21 and 30.
- The frame: Linux's `pt_regs` order with the vector beside the error code, 176 bytes, a multiple of 16, so no stack alignment flag is needed.
- `irq/` started (layer 6): the exception names, the table, and for now a panic on every exception. In QEMU `ud2` panics `invalid opcode, vector 6`; the call stack starts inside the handler and skips the faulting function, fixed by the next stage's report.
- The table-register struct for `lgdt` and `lidt` merged into one in `arch/gdt.h`.
- Eleven tests; five planted bugs (vector 21 dropped from the mask, into's privilege moved to vector 5, every stub pushing a fake error code, the gate's middle offset shifted by 15, two frame fields swapped) each failed one. With the mask wrong, the stub test still passed, as stubs and C read the same mask: the test against the manuals' list caught it.

### `exception-report` (Dec 1, 2026)

- A kernel fault prints Linux's oops lines to the letter, read from Linux's fault.c, dumpstack.c and process_64.c: the page fault's three lines, `Oops: <name>: <code> [#1]`, RIP named, the 64 code bytes around it, the registers, then `Kernel panic - not syncing: Fatal exception`.
- The call stack starts at the faulting function's frame (`panicFrom`): before, it started inside the handler and skipped the faulting function. In QEMU the null read names `runPanicTests+0x36` with `<48> 8b 00` (`mov (%rax),%rax`) at RIP.
- Code bytes are read only when all 64 lie in the kernel's code, so the report cannot fault again; NX told from SMEP by the address's half, where Linux reads the page's entry.
- A test found a real bug before any plant: `%#llx` writes a zero offset as `0`, Linux's `%pS` as `0x0`.
- The walk plant (the stack from the handler's own frame) first passed the boot test, as its expected lines matched either stack. The runner gained `--reject`, and the entry's common path an ELF symbol, so such a walk names `interruptCommon` and fails.
- Eleven report tests, two boot tests (`ud2`, a null read), one runner test; nine planted bugs (the reason's order, NX and SMEP swapped, RIP's bracket moved, RIP looked up less 1, the null bound, the error code's mask, two registers swapped, the walk's frame, the runner's reject inverted) each failed a test.

### `ist-stacks` (Dec 1, 2026)

- #DF, NMI, #DB and #MC each on its own 8 KiB stack from vmalloc, Linux's sizes and IST order; vmalloc's guard pages, one after every range, leave an unmapped page below each stack too. The four are had before any gate moves.
- A gate is moved onto its stack only after the stack's top is in the TSS: one naming an empty slot loads RSP with 0. Until vmalloc is up the gates run on the interrupted stack, as Linux's early IDT.
- A #DF or #PF whose CR2 lies in a watched stack's guard page says which stack overflowed, Linux's `handle_stack_overflow` to the word, and panics `TASK stack guard hit`.
- `boot-stack-overflow-test` recurses into the boot stack's guard page and reaches the panic screen; with the gate left off its IST stack, or the stack's top set to its bottom, QEMU resets and closes, the failure the IST prevents. The next roadmap item's guard-page test is this one.
- Again `%#llx` would have printed Linux's `error_code: 0x0` as `0`; written `0x%llx`.
- Five new tests; five planted bugs (the gate's IST dropped, the guard's lowest byte missed, the overflow's error code kept, the stack's top at its bottom, the #DF not checked for a guard hit) each failed a test, three of them a boot test.

### `idt-readonly` (Dec 2, 2026)

- The interrupt table is read-only once the boot is done, as Linux's: written while the kernel starts (filled, loaded, the IST's gates moved), then write-protected, so a stray or hostile write cannot point an exception elsewhere.
- Not by splitting a huge page: the kernel's data is mapped in pages up to 2 MiB, and the IDT's page may sit inside one. Linux's own mechanism instead, `__ro_after_init`: a linker section, `.data..ro_after_init`, first in the data and mapped apart, then `memoryProtectAfterInit`, Linux's `mark_rodata_ro`. Any later data set once at boot can go there too.
- `pageTableChange`, Linux's `change_page_attr_set_clr`, shares unmapping's walk (each leaf keeps some bits, gains others), so it is checked whole first; it refuses a range cutting a huge page, which Linux would split and nothing asks yet.
- `boot-idt-write-test` writes to the table where `sidt` says it is: `error_code(0x0003) - permissions violation`. Hiding the table's address, Linux's other half, waits for KASLR.
- `memory.md` had reached its 20 KB budget with this; its page-table sections moved whole to `paging.md` in a commit of their own before this one.
- Six tests; five planted bugs (clear ignored, holes skipped, any bit allowed, the section not mapped apart, the IDT out of the section) each failed one, two of them a boot test.

### `boot-fault-wx` (Dec 2, 2026)

- Six boot tests fault on purpose, Linux's lkdtm cases by its names (`drivers/misc/lkdtm/perms.c`, read through GitHub's API): `WRITE_KERN`, `WRITE_RO`, `EXEC_RODATA`, `EXEC_STACK`, `EXEC_KMALLOC`, `EXEC_VMALLOC`. Each kind of mapping the kernel makes (its image's code, read-only data and data, the direct map, vmalloc) is now seen to refuse the access it must, on the CPU, not only in the tables' read-back.
- One choice setting, `test-fault=`, not six switches: the cases are a table, as lkdtm's, and its `lkdtm.cpoint_type=` takes the same names.
- An exec case writes a `ret` and calls it, where lkdtm copies its `do_nothing()` (for function descriptors on other CPUs); a write case puts back the byte it read. A missing protection then returns and logs `FAIL`, and the boot goes on, which the test refuses.
- Left out: `EXEC_DATA` (the boot stack lies in the image's data, the same mapping as `EXEC_STACK`), `WRITE_RO_AFTER_INIT` (`boot-idt-write-test`), the user-space cases (no user mode yet).
- The expected lines are written once for the write cases and once for the exec cases; the tests are listed in `BOOT_TESTS` by name, as the docs check reads only plain words there. Listing them through variables hid every boot test from it, which it caught.
- Six planted bugs (code writable, read-only data writable or executable, the boot stack's data, the direct map and vmalloc executable, each with the boot's read-back of it loosened) each failed its test with `test-fault: FAIL`. All six faulted as wanted on the first run; each boot takes about 3 s.

### `acpi-tables` (Dec 2, 2026)

- Research first (`docs/research/ACPI.md`): uACPI in full needs about 43 kernel functions (a clock, sleeping semaphores, PCI configuration, the SCI's interrupt) and its table-only mode would duplicate our own code, so it moved to phase 6, before PCI, by the user's go; this step reads the static tables ourselves.
- Limine's RSDP joins the hand-over as a physical address: from base revision 4 Limine gives it in its own direct map, and ours holds RAM only.
- `ioMap` takes flags as Linux's `ioremap_prot`: a memory type and `PAGE_WRITE` only where the kernel writes. Firmware's tables are mapped read-only and write-back; the screen asks for `PAGE_WRITE`.
- The RSDP is refused on a bad signature or checksum, as every kernel read refuses it; a bad table checksum only warns, as Linux, FreeBSD and uACPI, so firmware that boots elsewhere boots here. Lengths are always checked, with a 16 MiB roof on any table.
- Where ACPICA keeps a broken XSDT, we fall back to the RSDT the firmware also gave. `acpi=` takes Linux's `force`, `off` and `rsdt`; QEMU under OVMF gives both roots, and `boot-settings-test` boots on the RSDT.
- QEMU's tables log as Linux logs them under OVMF, the XSDT's empty creator field included (`(v01 BOCHS  BXPC     00000001      01000013)`).
- Twenty-one tests; fifteen planted bugs each failed one, two only after a fix: a kept null entry was dropped later with a warning, so the count still matched (the test now refuses the warning), and the first revision-0 plant changed nothing, as the XSDT is read only from revision 2. A missing RSDP request failed `boot-test`.

### `acpi-madt` (Dec 2, 2026)

- The MADT read into our own structs (CPUs, IOAPICs, overrides, NMI sources, local NMI pins), its lines matching Linux's line for line in QEMU, read from Linux's `arch/x86/kernel/acpi/boot.c` and `drivers/acpi/tables.c`.
- Checked whole before any pass: no entry past the end, none shorter than its type's structure, none of length under 2. A zero length loops Managarm's, SerenityOS's and the `acpi` crate's walks forever; its plant here hung the tests, the hang counted as caught.
- Linux's CPU rules: Online Capable only from ACPI 6.3 (the FADT's version), disabled entries counted only under a hypervisor before that. QEMU sets CPUID's hypervisor bit, so `-smp 4,maxcpus=8` shows `Allowing 4 present CPUs plus 4 hotplug CPUs`; with the rule inverted, `boot-smp-test` fails.
- Overrides keep the firmware's flags: Linux applies its fixes (IRQ 0's trigger, the SCI's flags) when it routes, so they go to the IOAPIC's step.
- A new console is first sent every line still in the ring, so a test's 8 KiB collector filled with earlier tests' lines and three ACPI table tests failed only in the full run. `collectFromNow` in `tests/log_helpers.c` empties the collector after the console joins.
- The runner's `--smp`: a count and `key=count` pairs only reach QEMU.
- Sixteen tests (fourteen MADT, two runner); twenty planted bugs each failed one. "x2APIC entries below 0xff kept" passed at first, as the test's x2APIC IDs repeated the local ones and the repeat check hid the rule; an x2APIC entry with an ID of its own now catches it.
- The MADT's lines pushed `boot-screen-test` past its 50 rows: 50 lines from the banner to `test-screen: drawn`, the banner scrolled off. The screen test now runs right after memory starts, its last lines memory's stats, so every system started later stays off its screen.

### `acpi-fadt` (Dec 2, 2026)

- The FADT read into our own struct (DSDT and FACS addresses, SCI, boot flags, fixed flags, the PM timer's port, the reset register) by ACPICA's rules, from Linux's `tbfadt.c`, `tbdata.c`, `utcksum.c` and x86's `acpi_parse_fadt`, read fresh for this stage.
- Read where the root's list reaches it, as `acpi_tb_parse_fadt`, so the DSDT and FACS lines follow FACP in QEMU's log as in Linux's, and `PM-Timer IO Port: 0x608` comes before the MADT's lines. The list gets room for the three tables a FADT can name.
- Only the length is trusted: a zeroed 276-byte copy, so a short FADT reads as zeros; boot flags cleared up to ACPI 2.0's length. x86 Linux's revision cut-off is 3 (`FADT2_REVISION_ID`), not 2 as the name suggests.
- Linux lists both FACS addresses even when equal, as its duplicate check is off at boot; the FACS used is the 32-bit one, ACPICA's default since resume failed from the 64-bit one on some machines. The FACS has no checksum and none is checked; its line has no brackets.
- The PM timer's block alone is converted (32-bit into 64-bit, the mismatch, length and default-width warnings): the PM1 and GPE blocks are uACPI's in phase 6. `acpi_force_32bit_fadt_addr` is left out until a machine needs it.
- `lib/bytes.h` holds the little-endian loads the MADT had to itself; `logBiosWarning` prefixes ACPICA's `ACPI BIOS Warning (bug): `. `onlineCapableHolds` reads the parsed version instead of peeking at byte 131.
- Sixteen tests (eleven FADT, five list); twenty-three planted bugs each failed one, three after fixing the plant: two left a name unused, so `-Werror` stopped the build, and one swapped a list entry with itself.

### `apic-local` (Dec 2, 2026)

- Research first, four parts at once (`docs/research/APIC.md`, `docs/research/TIME.md`), and the step split into four stages. The user's go: the invariant TSC required (unless `tsc=reliable`), and the clock interface moved into this step from a later line.
- x2APIC whenever the CPU has it, FreeBSD's policy, where Linux on bare metal waits for the IOMMU's interrupt remapping; xAPIC kept behind the same register table for Ryzen 1000 and 2000 and DMAR opt-outs, as Intel is dropping xAPIC and some firmware locks x2APIC on.
- The choice and the bring-up are pure over `struct ApicOps`, so the tests run Linux's `setup_local_APIC` order on a fake APIC that records every write, ends the highest vector at each EOI and latches the ESR.
- LINT pins from the MADT's NMI entries (FreeBSD's way), on the boot core only (Linux's default), where Linux hard-codes LINT1.
- The test build's fake ports moved to `tests/fake_ports.c`, routing to the UART and a new fake pair of 8259s.
- QEMU's default CPU gained `+x2apic`; `boot-xapic-test` boots with `nox2apic`. Both passed on their first boot, and `boot-cpu-max-test` and `boot-smp-test` too.
- The self-IPI check first proved only that the interrupt came; with the handler's EOI planted out the boot still passed, so it now reads the in-service bit back and panics if the interrupt was never ended.
- Forty-six tests (thirty-two APIC, five dispatch, six 8259, three DMAR) and the runner's CPU test changed, seen failing first; seven planted bugs each failed one, one after fixing the plant: removing the fallback left a name unused, so `-Werror` stopped the build.

### `apic-ioapic` (Dec 2, 2026)

- The IOAPIC pure over a register table, as the local APIC, so Linux's `mp_register_ioapic` checks and `clear_IO_APIC` run on a fake chip that keeps the remote IRR read-only and clears it on an edge write or a matching EOI.
- Linux's registration code read again before building: the research said the chip's own ID wins on 64-bit; `io_apic_unique_id` keeps the MADT's when free. Corrected in `docs/research/APIC.md`.
- Two departures from Linux, both stricter: a GSI range around another is refused (Linux checks only the new range's ends), and an ID that does not take is a warning, not a `BUG_ON`.
- The chips are `kmalloc`'d for the MADT's count, not Linux's fixed 128.
- Vector maps a core from the start, with "free in every map passed" for level lines (Managarm's warning about shared vectors and broadcast EOIs); 0x80 kept out for 32-bit programs' `int 0x80`. One map until the other cores start; the cores' roadmap line now names the maps and the IOAPIC's lock.
- The ISA table's reserved-flag warnings come once at build time, where Linux warns at each use.
- COM1's transmitter-empty interrupt proves a line end to end; a missing interrupt is an error line, not a panic, as the kernel runs on polled. It passed on its first boot, x2APIC and xAPIC; with the unmask planted out the boot test failed on `never came`.
- Forty-five tests (thirty-eight IOAPIC, four vector maps, three serial), seen failing: forty-three planted bugs each failed one, six after fixing the plant: four left a name unused, so `-Werror` stopped the build; one tested the wrong path (on an old chip the clearing path's final edge write clears the IRR itself, so the trigger flip is tested through `ioApicEndLevel`); and one vector test gave the same answer with one map as with two, so it was strengthened.

### `runner-progress` (Dec 2, 2026)

- The user asked why the test window sat silent after the bar: only `tests.exe` wrote to the window's screen (`CONOUT$`); the checks and the 26 boot tests printed to the log alone, for a minute or two.
- The same way out for the rest: `tools/window.py` writes a line to `CONOUT$`, nothing without a window or off Windows (where `CONOUT$` would be a new file). The checks announce themselves; each boot ends with a line in the bar's look, its place given by make (`countTo`, numbers in make alone, no shell).
- Copying all of make's output to the window was the other way; it would have buried the bar under hundreds of compile lines.
- Six tools' tests (three each), seen failing: eight planted bugs each failed one, one after fixing the test: with the boot mocked the real time is about 0.0 s, so a planted 0 passed; the test now fixes the clock.

### `tsc-clock` (Dec 2, 2026)

- The clock: the TSC read as nanoseconds since the kernel's entry, by one 128-bit multiply and a shift of 32, so no tick or rebase is ever needed (2^64 ns is 584 years). The base and multiplier sit behind a sequence counter, so stage 4 can refine the rate with time carrying on, neither jumping nor going back.
- The rate's maths is pure, so the tests run Linux's calibration on a simulated machine: a TSC, a PM timer counting the same time, a read's cost, SMIs where wanted. Measured within 200 ppm at 1.8, 2.4 and 3 GHz, across both widths' wraps.
- 128-bit division by `divq` (`src/lib/wide.h`): Clang turns it into a call to compiler-rt's `__udivti3`, which the freestanding kernel does not link; seen before any build failed.
- CPUID 0x16's base clock is the last resort, not only the plausibility check the research planned: with no PM timer (hardware-reduced ACPI) and no crystal, a nominal rate the timer can refine beats a panic. Linux does the same on Skylake.
- AMD's two checks from Linux came along: `lfence` made dispatch-serializing (DE_CFG), so `lfence; rdtsc` is ordered, and HWCR's TscFreqSel warned about.
- In QEMU (TCG): the rate from the PM timer over three 50 ms windows (QEMU's hypervisor bit gives Linux's longer windows) came within about 100 ppm of the host's nominal rate; the boot reaches the interrupts at 0.21 s.
- The clock's own lines are logged after it goes to the log, so they carry the time too; the panic screen's test now reads `] Call trace:`, as the panic's lines are no longer at 0.
- Twenty-one tests (six clock, eleven rate, two division, the settings tables, `boot-untrusted-tsc-test`), seen failing: fourteen planted bugs each failed one, four after fixing the plant: two left a name unused, so `-Werror` stopped the build; two tests passed with their bug, so the rounding test now reads 1000 s at 2.4 GHz, and a new one stalls one window's last reference to check the lowest window is kept.

### `timer-oneshot` (Dec 2, 2026)

- One queue of timer events a core, in the red-black tree the vmalloc area already uses (Linux's timerqueue): the hardware is written only when the earliest deadline changes, so a later event costs no write and an idle core no interrupt. A single deadline a core was the simpler way; the clock's refinement and the boot's checks already needed two events, and the scheduler will need many.
- The TSC deadline or the APIC timer one-shot, chosen as Linux does, with its errata table of 19 microcode revisions checked against `deadline_match` and `intel-family.h` in Linux's master. The research's plan also asked for an invariant TSC with an exact rate; Linux asks neither, and an exact rate would have taken the deadline from the test laptop, whose Kaby Lake crystal CPUID leaves 0.
- The APIC timer's rate kept as counts per TSC cycle, not Hz: the refinement then changes only the clock, and the timer follows with nothing to redo.
- `clockCycles`, the clock's inverse, by a division rounded up rather than a second multiplier: a multiplier rounds, so a deadline could read a few hundred ns early after 1000 s and fire twice; the division is exact, the first cycle reading the time.
- In QEMU (TCG) it passed on its first boot: the APIC timer measured within 50 ppm of QEMU's 1 GHz, the 1 ms check fired 0.6 to 1.7 ms late (emulation), and the refinement a second on stayed well within 1%. The boot now ends halted with interrupts on, no tick; `test-idle` proves the timer wakes it, adding 1.5 s to `boot-test` alone.
- The heredoc trap of `.claude/rules/tooling.md` struck once more: a Python edit of the Makefile lost its line-end backslashes, and the edit's own check refused it before writing.
- Thirty-one tests (twenty-two timer, three clock, three refinement, three APIC timer set-up), seen failing: twenty-six planted bugs each failed one, four after fixing: two plants left a name unused, so `-Werror` stopped the build; one hit code its test does not guard; and one test was missing, a timer running out mid-window, now `aTimerThatRanOutGivesNoRate`. A fifth plant changed nothing (`<` for `<=` at the clock's base reads the same) and was dropped. A timer planted dead panicked `boot-test` with `an event 1 ms ahead never fired`.
