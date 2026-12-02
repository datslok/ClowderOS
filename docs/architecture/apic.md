# The local APIC and the old PICs

Covers: `src/irq/apic.c`, `src/irq/apic.h`, `src/irq/vectors.c`, `src/irq/vectors.h`, `src/irq/pic8259.c`, `src/irq/pic8259.h`, `src/arch/apic.h`, `src/acpi/dmar.c`, `src/acpi/dmar.h`

How each core's interrupt controller is brought up, how vectors 32-255 reach their handlers, and how the two old 8259 PICs are silenced. Why this design, and how Linux, FreeBSD, Managarm, Haiku and Asterinas do it: `docs/research/APIC.md`. Tests: `tests/apic_test.c`, `tests/vectors_test.c`, `tests/pic8259_test.c`, `tests/acpi_dmar_test.c`; the boot tests in `docs/architecture/boot.md`.

## At boot

`startInterrupts` (`src/init/main.c`) runs once ACPI's tables are read, interrupts still off:

- **The 8259s** (`pic8259Silence`): when the MADT says they exist (PCAT_COMPAT) they are not probed, as Linux's `probe_8259A`; otherwise a mask written must read back, or `Using NULL legacy PIC`. Then Linux's `init_8259A`: moved to vectors 0x30-0x3f, the slave on line 2, 8086 mode, and every line masked after the initialization words, which clear the masks. Two microseconds after each word and a hundred at the end, as Linux's `outb_pic` and `udelay(100)`, by writes to port 0x80 (Linux's `io_delay`), as there is no clock yet. `boot: 8259: moved to vectors 0x30-0x3f, every line masked`.
- **The APIC** (`apicStart`): the mode chosen and logged, the registers reached through it, the core brought up, the handlers set, then a self-IPI checked.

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
- **xAPIC** (`apicXapicOps`): the page at the MSR's base, masked to the CPU's physical bits, mapped uncached and writable by `memoryMapRegisters` (`init/memory.h`), never moved. An IPI waits for the last one's delivery, then writes the destination's high word, then the low word, which sends.
- **Fakes:** the tests give a fake register file (`tests/apic_test.c`) that records every write in order, ends the highest in-service vector at each EOI, and latches the ESR at each write; the xAPIC's ops run on a page in RAM.

## A core's bring-up

`apicSetUpCore`, Linux's `setup_local_APIC`:

- **SVR's enable bit cleared** first, as a kexec may have left it on.
- **Every LVT masked:** timer, LINT0, LINT1, error, and the PMC, thermal and CMCI entries where the version register's highest LVT (`apicMaxLvt`) says they exist.
- **TPR = 0x10:** vectors 16-31 would look like exceptions.
- **Stale vectors:** an EOI for each bit in service, as a higher vector may have preempted a lower; what stays is `APIC: Stale ISR: <bitmap>`, and what waits `APIC: Stale IRR: <bitmap>`, the eight words as Linux's `%256pb` prints them (`apicBitmapText`).
- **SVR = enabled, spurious vector 0xff,** EOI broadcast suppression off (Linux never uses it).
- **LINT pins** (`apicLint`): an MADT NMI entry naming the core (its ACPI ID, or every CPU) puts NMI on that pin, unmasked, with its polarity (conforming is active high); NMI is always edge. Only the boot core takes the external NMI, Linux's default (`apic_extnmi=bsp`), so one core reports it. With no NMI entries at all, Linux's fixed wiring, LINT1 NMI. Otherwise LINT0 ExtINT and LINT1 NMI, both masked.
- **Errors:** the ESR written 0 (Pentium erratum 3AP), the error LVT on vector 0xfe, the ESR written 0 again, as the SDM asks (Linux's `lapic_setup_esr`); no ESR below four LVTs.

## Vectors 32-255

`irq/vectors.h` holds Linux's numbers (0x20 the first device vector, 0x30 the 8259s' first, 0xec the local timer, 0xf6 irq_work, 0xfe errors, 0xff spurious) and a handler a vector, set by `irqSetHandler`. `interruptDispatch` (`irq/exceptions.c`) sends vectors from 32 to `irqDispatch`: its handler, else the unexpected handler, else the fault report and panic, as before the APIC existed.

- **0xff, spurious:** no EOI, `Spurious APIC interrupt (vector 0xFF) on CPU#0, should never happen.`
- **0xfe, errors:** the ESR written then read, the EOI, `APIC error on CPU0: 40 : Received illegal vector` (`apicErrorText`, Linux's names); at warning level, where Linux's is debug, as nothing else shows it.
- **Any other vector without a handler:** an EOI only when the ISR shows it in service (`apicAckUnexpected`), `Spurious interrupt (vector 0x41) on CPU#0. Acked` or `Not pending!`, as Linux's `spurious_interrupt`.
- **The core's number** is 0 in these lines until the other cores start.

## The self-IPI check

A self-IPI on vector 0xf6 (Linux's irq_work vector, which is a self-IPI), interrupts on while a flag is polled for up to a million pauses (milliseconds; there is no clock yet), off again. It must come, and its in-service bit must be clear after: the APIC, the gate, the dispatch and the EOI proven together. `APIC: self-IPI on vector 0xf6 taken and ended`; otherwise a panic, as no interrupt would work.

## Cost

Nothing at idle. An EOI is one register write through one indirect call; the boot spends about 120 port writes on the 8259s and one page of address space on an xAPIC.
