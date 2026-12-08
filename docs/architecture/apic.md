# The local APIC, the IOAPICs and the old PICs

Covers: `src/irq/apic.c`, `src/irq/apic.h`, `src/irq/vectors.c`, `src/irq/vectors.h`, `src/irq/ioapic.c`, `src/irq/ioapic.h`, `src/irq/lines.c`, `src/irq/lines.h`, `src/irq/pic8259.c`, `src/irq/pic8259.h`, `src/arch/apic.h`, `src/acpi/dmar.c`, `src/acpi/dmar.h`

How each core's interrupt controller is brought up, how vectors 32-255 reach their handlers, how device lines travel through the IOAPICs, and how the two old 8259 PICs are silenced. Why this design, and how Linux, FreeBSD, Managarm, Haiku and Asterinas do it: `docs/research/APIC.md`. Tests: `tests/apic_test.c`, `tests/vectors_test.c`, `tests/ioapic_test.c`, `tests/pic8259_test.c`, `tests/acpi_dmar_test.c`; the boot tests in `docs/architecture/boot-tests.md`.

## At boot

`startInterrupts` (`src/init/main.c`) runs once ACPI's tables are read, interrupts still off:

- **The 8259s** (`pic8259Silence`): when the MADT says they exist (PCAT_COMPAT) they are not probed, as Linux's `probe_8259A`; otherwise a mask written must read back, or `Using NULL legacy PIC`. Then Linux's `init_8259A`: moved to vectors 0x30-0x3f, the slave on line 2, 8086 mode, and every line masked after the initialization words, which clear the masks. Two microseconds after each word and a hundred at the end, as Linux's `outb_pic` and `udelay(100)`, by writes to port 0x80 (Linux's `io_delay`), as there is no clock yet. `boot: 8259: moved to vectors 0x30-0x3f, every line masked`.
- **The APIC** (`apicStart`): the mode chosen and logged, the registers reached through it, the core brought up, the handlers set, then a self-IPI checked. Another core's (`apicStartCore`): the boot core's mode through the same MSR steps (a mode it cannot take panics), the boot core's ops and xAPIC page, the same bring-up with both pins masked; nothing logged but stale vectors.
- **The IOAPICs** (`irqLinesStart`): a vector map a possible core, the boot core marked online, each chip the MADT lists registered and cleared, the ISA table built. COM1's line is checked (`irqLinesCheckSerial`) once the other cores run.

## The mode

`apicChoose` is pure: what firmware left in `IA32_APIC_BASE`, whether the CPU has x2APIC, whether firmware locked it on (MSR 0xbd, read only where `IA32_ARCH_CAPABILITIES` exists), the DMAR's opt-out flag and the `nox2apic` setting in; the mode, the reason and the MSR writes out.

| Firmware left | Then | Logged, as Linux |
|---|---|---|
| xAPIC, CPU has x2APIC | x2APIC on | `x2apic enabled` |
| x2APIC on | kept, the opt-out too (FreeBSD's) | `x2apic: enabled by BIOS, switching to x2apic ops` |
| xAPIC, DMAR opts out | xAPIC | `x2apic is disabled because BIOS sets x2apic opt out bit.` |
| xAPIC, `nox2apic` | xAPIC | |
| x2APIC on, `nox2apic` | off, through disabled | `x2apic already enabled.`, `x2apic disabled` |
| x2APIC on, `nox2apic`, ID 255 or more, or locked | kept | `Apicid: %08x, cannot enforce nox2apic`, or `APIC locked in x2apic mode, can't disable` |
| xAPIC, no x2APIC | xAPIC | |

- **The MSR's steps:** disabled to x2APIC and x2APIC to xAPIC fault (the SDM; QEMU's `apic_set_base_check`), so a disabled APIC becomes xAPIC first, and x2APIC goes to xAPIC through disabled: up to two writes.
- **Then** `APIC: Switched APIC routing to: physical x2apic` or `physical flat`, Linux's driver names: destinations are always physical.
- **Where we differ from Linux:** Linux turns x2APIC on bare metal only with the IOMMU's interrupt remapping, as the IOAPIC and MSI address only APIC IDs up to 255 without it. We turn it on whenever the CPU has it (FreeBSD's policy), and the cores step refuses CPUs above 255 until remapping exists, as Linux does in a guest.
- **The DMAR** (`acpi/dmar.h`), Intel's VT-d table, is read for its flags only: `DMAR: Host address width 39`; a table shorter than its 48-byte header or with a width under a page's bits is refused (`Invalid DMAR haw`). `acpiX2apicOptOut` answers the APIC.

## Reaching the registers

`struct ApicOps`: read, write, send an IPI, the core's APIC ID, and the routing's name. The bring-up is written once against it.

- **x2APIC** (`apicX2apicOps`): MSR 0x800 + offset / 16 (`arch/apic.h`'s `x2apicRead`, `x2apicWrite`); the ICR one 64-bit write, the destination in its high half, after `mfence; lfence`, as that write is not serializing (Linux's `weak_wrmsr_fence`, which Linux drops on AMD; kept everywhere until measured). The EOI needs no fence.
- **xAPIC** (`apicXapicOps`): the page at the MSR's base, masked to the CPU's physical bits, mapped uncached and writable by `memoryMapRegisters` (`init/memory.h`), never moved. An IPI waits for the last one's delivery, then writes the destination's high word (not with a shorthand, which names it, as Linux's `__default_send_IPI_shortcut`), then the low word, which sends.
- **The two sends an NMI may make** (`apicSelfIpi`, a fixed vector by the self shorthand; `apicSendNmi`, an NMI to an APIC ID, as the self shorthand is invalid with NMI delivery): in xAPIC mode they also wait after sending until the IPI has left, as Linux's irq_work raise, so a sender they interrupted finds the ICR idle again (`docs/architecture/nmi.md`). `apicSendIpi`, a fixed vector to an APIC ID, waits the same way; it sends the stop vector.
- **Turned off** (`apicDisable`, Linux's `disable_local_APIC`): every LVT masked, then the APIC soft-disabled; an NMI sent to it still comes. A stopped core's last step (`docs/architecture/stop.md`).
- **INIT** (`apicSendInit`), Linux's `send_init_sequence`: asserted then deasserted, both level-triggered, to an APIC ID, with no delay between, as Linux's `init_udelay` is 0 since the Pentium Pro. A core sent it waits for a STARTUP IPI, as one never woken (`docs/architecture/smp.md`).
- **Waking a core** (`apicWakeCore`), Linux's `wakeup_secondary_cpu_via_init`: the ESR cleared (written first only past 3 LVTs, the Pentium's erratum 3AP), INIT asserted, the INIT delay, INIT deasserted; then two STARTUP IPIs (delivery 0x600, the trampoline's page as vector; every x86-64 APIC is integrated, so both), each with the ESR cleared before, 10 µs, a wait for the ICR, 10 µs (300 and 200 with an INIT delay), and the ESR read through `0xef`. The ICR's wait is Linux's 1000 polls 100 µs apart; the x2APIC's ICR has no pending bit and reads idle at once. Errors stop it, `-EIO`: `APIC never delivered???`, `APIC delivery error (40)`. The waits come through `ApicWakeDelays`, the clock in the kernel.
- **Fakes:** the tests give a fake register file (`tests/apic_test.c`) that records every write in order, ends the highest in-service vector at each EOI, and latches the ESR at each write; the xAPIC's ops run on a page in RAM.

## A core's bring-up

`apicSetUpCore`, Linux's `setup_local_APIC`:

- **SVR's enable bit cleared** first, as a kexec may have left it on.
- **Every LVT masked:** timer, LINT0, LINT1, error, and the PMC, thermal and CMCI entries where the version register's highest LVT (`apicMaxLvt`) says they exist.
- **TPR = 0x10:** vectors 16-31 would look like exceptions.
- **Stale vectors:** an EOI for each bit in service, as a higher vector may have preempted a lower; what stays is `APIC: Stale ISR: <bitmap>`, and what waits `APIC: Stale IRR: <bitmap>`, the eight words as Linux's `%256pb` prints them (`apicBitmapText`).
- **SVR = enabled, spurious vector 0xff,** EOI broadcast suppression off (Linux never uses it).
- **LINT pins** (`apicLint`): an MADT NMI entry naming the core (its ACPI ID, or every CPU) puts NMI on that pin, unmasked, with its polarity (conforming is active high); NMI is always edge. Only the boot core takes the external NMI, Linux's default (`apic_extnmi=bsp`), so one core reports it. With no NMI entries at all, Linux's fixed wiring, LINT1 NMI. Otherwise LINT0 ExtINT and LINT1 NMI, both masked.
- **The timer** (`apicTimerSetUp`): its LVT on 0xec, one-shot with the divider at 1 written first, or TSC-deadline mode followed by `mfence`; masked while its rate is measured. Which mode and why: `docs/architecture/time.md`.
- **Errors:** the ESR written 0 (Pentium erratum 3AP), the error LVT on vector 0xfe, the ESR written 0 again, as the SDM asks (Linux's `lapic_setup_esr`); no ESR below four LVTs.

## Vectors 32-255

`irq/vectors.h` holds Linux's numbers (0x20 the first device vector, 0x30 the 8259s' first, 0xec the local timer, 0xf4 AMD's deferred machine-check errors, 0xf6 irq_work, 0xf8 the stop (Linux's `REBOOT_VECTOR`), 0xf9 corrected machine-check errors past a threshold, 0xfc a function run for another core (Linux's `CALL_FUNCTION_VECTOR`, `docs/architecture/stop.md`), 0xfd the scheduler's kick (Linux's `RESCHEDULE_VECTOR`, `docs/architecture/sched.md`), 0xfe errors, 0xff spurious; the two machine-check ones `docs/architecture/mce.md`) and a handler a vector, set by `irqSetHandler`, shared by every core. Device vectors (0x20 below 0xeb) are taken per core, so CPU 0's 0x20 and CPU 1's 0x20 are two lines: their handlers are a table a core instead (`irqSetCoreHandler`, 1.6 KiB a core, made by the lines' start), Linux's per-CPU `vector_irq`. One shared table let a line given back on CPU 1 erase CPU 0's on the same vector (`docs/MISTAKES_FIXED.md`). `interruptDispatch` (`irq/exceptions.c`) sends vectors from 32 to `irqDispatch`: its handler (the running core's own for a device vector), else the unexpected handler, else the fault report and panic, as before the APIC existed.

- **0xff, spurious:** no EOI, `Spurious APIC interrupt (vector 0xFF) on CPU#0, should never happen.`
- **0xfe, errors:** the ESR written then read, the EOI, `APIC error on CPU0: 40 : Received illegal vector` (`apicErrorText`, Linux's names); at warning level, where Linux's is debug, as nothing else shows it.
- **Any other vector without a handler:** an EOI only when the ISR shows it in service (`apicAckUnexpected`), `Spurious interrupt (vector 0x41) on CPU#0. Acked` or `Not pending!`, as Linux's `spurious_interrupt`.
- **The core's number** in these lines is the one its GS gives (`docs/architecture/per-core.md`).
- **Device vectors** (`vectorTake`, `vectorGive`): a 32-byte map a core (`struct VectorMap`, Linux's `irq_matrix`), the lowest vector from 0x20 below 0xeb (Linux's `FIRST_SYSTEM_VECTOR`), never 0x80, which 32-bit programs' `int 0x80` needs (Steam's 32-bit parts). Taken in the maps passed: an edge line's core, a level line's every core, as a level EOI reaches the IOAPICs by vector alone (Managarm's point). Every map is under one lock, Linux's `vector_lock`; the handler table needs none, each entry one pointer stored with release and read with acquire, so an interrupt never waits (`tests/vectors_cores_test.c`).
- **Which core** (`vectorTakeSpread`, Linux's `irq_matrix` choice): of the cores eligible, the one with the most free device vectors (202 on an empty map), the lowest-numbered on a tie. An edge line takes that core's lowest free vector, a level line the lowest free on every core. The boot core's 0x30-0x3f stay reserved (`vectorReserve`): the masked 8259s were moved there, and a spurious IRQ 7 or 15 can still arrive. So the boot core has 16 fewer free, and new lines go to the other cores first.

## The IOAPICs

`irq/ioapic.h` is pure over `struct IoApicOps` (read, write, EOI): the kernel's ops go through the chip's window (select at 0, data at 0x10, EOI at 0x40, 32-bit accesses, its 0x44 bytes mapped uncached by `ioMap`, which keeps their place in the page), the tests' through a fake chip that keeps the remote IRR read-only and clears it on an edge write or a matching EOI.

- **Registering** (`ioApicRegister`, Linux's `mp_register_ioapic`): refused with Linux's warnings for a zero address (`Bogus (zero) I/O APIC address found, skipping!`), an address taken (`address 0x%x conflicts with IOAPIC%d`), a full set, registers all ones (`I/O APIC 0x%x registers return all ones, skipping!`, then unmapped) or a GSI range overlapping another's (`GSI range [%u-%u] for new IOAPIC conflicts with GSI[%u-%u]`). Linux checks only the new range's ends; a range around another is refused here too. The ID: the MADT's when free, else the chip's own, else the first free one written to it (`io_apic_unique_id`); one that does not take is a warning, where Linux has a `BUG_ON`. Then `IOAPIC[0]: apic_id 0, version 32, address 0xfec00000, GSI 0-23`, the version in decimal.
- **Storage:** `kmalloc`'d for the MADT's count, so the cost grows with the chips there are, not Linux's 128.
- **Clearing** (`ioApicClear`, Linux's `clear_IO_APIC`), as firmware may leave pins on: SMI pins left alone; each other masked and read back; a remote IRR left set is ended (the entry made level first, as only a level entry's IRR is cleared by an EOI); then the entry written masked only, low word first. `Unable to reset IRR for apic: %d, pin :%d` when the IRR stays.
- **Writing an entry:** the high word first, so the low word's mask guards a half-written entry; masking writes the low word alone and reads it back, as the chip may still send until a read orders the write (Managarm).
- **Ending a level line at the chip** (`ioApicEndLevel`): the EOI register from version 0x20; before it, the trigger flipped to edge and back while masked (Linux's `__eoi_ioapic_pin`).
- **Routes** (`ioApicSetRoute`): fixed delivery, physical destination in the top byte (8-bit APIC IDs: bigger ones wait for interrupt remapping), trigger and polarity, written masked.

## The ISA table

`ioApicIsaBuild`, Linux's `acpi_parse_int_src_ovr` and `mp_override_legacy_irq`: each ISA line its own GSI, edge, active high; then each MADT override in order.

- **Flags** (the MPS INTI flags): polarity 1 high, 3 low, trigger 1 edge, 3 level, 0 conforming (ISA's edge, active high); the reserved 2 is warned of once here (`IOAPIC: Invalid polarity: 2, defaulting to low`, `IOAPIC: Invalid trigger mode 2 defaulting to level`), where Linux warns at each use.
- **IRQ 0 is made edge** when an override says level ("HUGE increase of timer interrupts"). An override from IRQ 16 or above is refused (`Invalid bus_irq %u for legacy override`), unless it is the SCI's. A GSI an override takes is no longer its own ISA line's, unless an override already moved that line: so two overrides can swap two lines.
- **The SCI** (the FADT's, none when hardware-reduced): conforming means level, active low, with or without an override (`acpi_sci_ioapic_setup`); an SCI above 15 is kept beside the table.
- **QEMU:** IRQ 0 on GSI 2, so ISA line 2 has none; 5, 9, 10, 11 level, active high; the SCI on 9.

## Lines

`irq/lines.h` holds the kernel's chips, ISA table and each core's vector map, APIC ID and whether it takes lines. A core takes them once its systems run (`irqLinesCoreOnline`, the last of `startCoreSystems`), and only with an APIC ID up to 0xfe: without interrupt remapping a line's entry names its core in 8 bits, 0xff being broadcast. `irqLineTakeIsa` follows an ISA line to its GSI, its chip and pin, takes a core and vector (`vectorTakeSpread`), sets the handler and routes the pin to that core, masked; `irqLineMask` unmasks it when its driver is ready; `irqLineGive` undoes it all. `irqLineEnd`, from the handler, is Linux's `ioapic_ack_level`: the TMR read, the APIC's EOI, and for a level line the core took as edge (an 82093AA erratum) the chip's own EOI too. No directed EOI yet.

**The COM1 check:** COM1's transmitter-empty interrupt on ISA IRQ 4, unmasked, interrupts on while a flag is polled (as the self-IPI), the port's interrupt turned off in the handler, then all of it given back. It runs once the other cores are up, so on more than one the interrupt crosses to another core: `IOAPIC: COM1's IRQ 4 on GSI 4, vector 0x20 on CPU#1, taken`, the core the one whose handler ran (`routed to CPU#1 but taken on CPU#0` is an error), or an error `never came`, not a panic, as the kernel runs on polled. Skipped without a working port (the test laptop) or an IOAPIC.

**Locks:** each pin change holds its chip's lock with interrupts off (Linux's `ioapic_lock`, one for all chips; one a chip costs the same), as the window is select-then-access and two cores at once would hit each other's register. Clearing takes it a pin at a time and logs outside it. A level line's end on a chip with the EOI register is one store and takes none. Tests: `tests/ioapic_test.c`, its fake chip counting every access made without the lock.

## The self-IPI check

A self-IPI on vector 0xf6 (Linux's irq_work vector, which is a self-IPI), interrupts on while a flag is polled for up to a million pauses (milliseconds; there is no clock yet), off again. It must come, and its in-service bit must be clear after: the APIC, the gate, the dispatch and the EOI proven together. `APIC: self-IPI on vector 0xf6 taken and ended`; otherwise a panic, as no interrupt would work.

## Cost

Nothing at idle. An EOI is one register write through one indirect call; a level line adds a TMR read. The boot spends about 120 port writes on the 8259s, one page of address space on an xAPIC and one a IOAPIC, about two hundred register accesses clearing QEMU's 24 pins.
