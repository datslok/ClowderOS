# ACPI's tables

Covers: `src/acpi/tables.c`, `src/acpi/tables.h`, `src/acpi/madt.c`, `src/acpi/madt.h`, `src/acpi/fadt.c`, `src/acpi/fadt.h`, `src/acpi/acpi.c`, `src/acpi/acpi.h`, `src/acpi/hpet.c`, `src/acpi/hpet.h`, `src/lib/bytes.h`

How the kernel finds and reads the firmware's description of the machine: the RSDP the loader hands over, the root table, and each table's header, read by our own code and logged as Linux logs them. Why this design, and how Linux, FreeBSD, Managarm, Asterinas and SerenityOS do it: `docs/research/ACPI.md`. uACPI, which runs the tables' bytecode, comes in phase 6. Tests: `tests/acpi_tables_test.c`, `tests/acpi_madt_test.c`, `tests/acpi_fadt_test.c`, `tests/acpi_hpet_test.c`; the boot tests in `docs/architecture/boot-tests.md`.

## Reading the tables

`acpiTablesRead` (`acpi/tables.h`) takes the RSDP's physical address and a `struct AcpiMemory`: map and unmap for firmware memory, allocate and free for the list. The kernel passes `ioMap` and the early allocator, then `kmalloc` (`acpiUseMemory`); the tests pass fake memory that counts every map, so each test checks every map was undone and every block freed.

- **The RSDP:** its 36 bytes copied out, then checked as ACPICA's `acpi_tb_validate_rsdp`: the signature `"RSD PTR "`, the checksum over its first 20 bytes, and from revision 2 the extended checksum over all 36. Any failure refuses it (`ACPI: RSDP at <address> refused: <reason>`), and the kernel runs on without ACPI. Revision 0 is ACPI 1.0's 20 bytes, so what follows is never read.
- **The root table:** the XSDT when the RSDP's revision is 2 or more and it names one, as the spec asks; the RSDT otherwise, or with `acpi=rsdt`. A refused XSDT falls back to the RSDT when the firmware gave one (`ACPI: XSDT at <address> refused: <reason>; using the RSDT`), where ACPICA has no fallback and Linux keeps a list of machines with broken XSDTs.
- **Fields are copied out,** never read in place: firmware's fields are often unaligned, so `lib/bytes.h`'s `load16`, `load32` and `load64` copy them (x86-64 is little-endian, as ACPI is).
- **Root checks:** its signature, a length with room for one entry at least and at most `ACPI_TABLE_SIZE_MOST` (16 MiB, so a garbage length cannot map gigabytes). The entries a length holds are rounded down, as uACPI; XSDT entries are only 4-aligned, so each is copied out, never read in place.
- **Each entry:** a null entry is skipped, as ACPICA. Otherwise its 36-byte header is mapped, copied into `struct AcpiHeader` and unmapped; a length shorter than the header or past the roof drops it with a warning (`ACPI: [SSDT] at <address> dropped: <reason>`), as does a header that cannot be mapped. The rest are kept in the root table's order in `tables->list`.
- **Checksums only warn,** as Linux, FreeBSD and uACPI: `ACPI BIOS Warning (bug): Incorrect checksum in table [XSDT] - 0xNN, should be 0xNN`, the byte the table should hold. The root's is checked as it is read, each table's at its first `acpiTableMap`, as Linux and uACPI check on first use; `checked` keeps it to one warning.

## What it logs

Linux's lines (`acpi_tb_print_table_header`), at the info level with the `ACPI: ` prefix: the RSDP first, then the root table, then each table in the root's order. QEMU under OVMF:

```
ACPI: RSDP 0x000000000F57E014 000024 (v02 BOCHS )
ACPI: XSDT 0x000000000F57D0E8 000054 (v01 BOCHS  BXPC     00000001      01000013)
ACPI: FACP 0x000000000F579000 0000F4 (v03 BOCHS  BXPC     00000001 BXPC 00000001)
ACPI: DSDT 0x000000000F57A000 002366 (v01 BOCHS  BXPC     00000001 BXPC 00000001)
ACPI: FACS 0x000000000F5DD000 000040
ACPI: APIC 0x000000000F578000 0000B0 (v03 BOCHS  BXPC     00000001 BXPC 00000001)
```

- **Fields:** signature, physical address, length, revision, OEM ID, OEM table ID, OEM revision, creator ID and revision; the RSDP's length is 20 before revision 2. The FACS has only a signature and a length, so its line stops there. A character that does not print shows as `?` and a 0 ends the field, ACPICA's `acpi_tb_fix_string`.
- **Not printed:** Linux's `Reserving <table> table memory` lines. Linux reserves the tables in memblock; here they lie in ACPI memory the buddy never takes (`docs/architecture/memory.md`), so there is nothing to reserve.

## Using a table

- `acpiTableFind(tables, "APIC", 0)`: the instance-th table with a signature, as Linux's `acpi_get_table`; nullptr if there is none.
- `acpiTableMap` maps it whole for reading and checks its checksum at the first map, except the FACS's, which has none (ACPICA's `acpi_ut_verify_checksum`); `acpiTableUnmap` takes the mapping back.

## The MADT

`madtRead` (`acpi/madt.h`) turns the MADT's bytes into `struct Madt`: the CPUs, the IOAPICs, the interrupt source overrides, the NMI sources and the local APICs' NMI pins, each list in one block from the caller's allocator. It is pure, so `tests/acpi_madt_test.c` builds MADTs by hand.

- **Checked whole first,** as Linux's `BAD_MADT_ENTRY` and more: no entry running past the table, none of length under 2 (a zero length loops other kernels forever), none shorter than its type's structure. A broken MADT is refused whole (`ACPI: MADT refused: <reason>`), as Linux refuses it; the kernel then runs on one core. Types it does not use (OEM's, other architectures') are stepped over by their length.
- **Linux's passes, one a kind,** so the log matches Linux's line for line: the address override, the CPUs (local APIC and x2APIC entries together, in table order), the x2APIC then local APIC NMIs, the IOAPICs, the overrides, the NMI sources.
- **Which CPUs count,** Linux's `acpi_is_processor_usable`: an enabled one; a disabled one when Online Capable is set, from ACPI 6.3 (the FADT's version, as 6.2b firmware wrote MADT revision 45); before 6.3, a disabled one only under a hypervisor (CPUID's hypervisor bit, where Linux names the hypervisor), as QEMU lists its hotplug slots disabled. A real machine's disabled entries without the bit are slots for bigger chips the socket could take.
- **IDs:** local APIC ID 0xff and x2APIC ID 0xffffffff are no CPU. With usable local APIC entries, x2APIC entries below 0xff are skipped (an Ivy Bridge-EP listed every CPU twice). An APIC ID listed twice is one CPU, present if either entry says so.
- **Overrides keep the firmware's flags;** Linux's fixes to them (IRQ 0's trigger, the SCI's flags, overrides past IRQ 15) belong to the IOAPIC's routing. Reserved flag bits warn (`INT_SRC_OVR unexpected reserved flags: 0x10`), as does an NMI on a pin other than LINT1.
- **What it logs:** Linux's lines, the CPUs and IOAPICs at the debug level as in Linux; then `ACPI: Using ACPI (MADT) for SMP configuration information` (`for processor (LAPIC)` without an IOAPIC) and `CPU topo: Allowing N present CPUs plus M hotplug CPUs`. QEMU with `-smp 4,maxcpus=8`:

```
ACPI: LAPIC (acpi_id[0x07] lapic_id[0x07] disabled)
ACPI: LAPIC_NMI (acpi_id[0xff] dfl dfl lint[0x1])
ACPI: IOAPIC (id[0x00] address[0xfec00000] gsi_base[0])
ACPI: INT_SRC_OVR (bus 0 bus_irq 0 global_irq 2 dfl dfl)
ACPI: INT_SRC_OVR (bus 0 bus_irq 9 global_irq 9 high level)
CPU topo: Allowing 4 present CPUs plus 4 hotplug CPUs
```

## The FADT

The FADT describes the fixed hardware: where the DSDT and FACS are, the SCI's interrupt, which legacy devices exist, the PM timer, the reset register. ACPICA reads it the moment the root table's list reaches it (`acpi_tb_parse_fadt`), so `acpiTablesRead` does too: the first FADT is read into `tables->fadt` by `fadtRead` (`acpi/fadt.h`), then the DSDT and each FACS address it names are listed right after it, in the list and in the log. A later FADT is listed, not read. `fadtRead` is pure, so `tests/acpi_fadt_test.c` builds FADTs by hand.

- **Only the length is trusted,** as ACPICA: the FADT is copied into a zeroed 276-byte one, so a short FADT reads as zeros past its end. In a FADT of ACPI 2.0's 132 bytes or fewer the boot flags are 0, as they were reserved bytes firmware filled. A FADT longer than ACPI 6.1's 276 bytes is read up to them, with ACPICA's warning.
- **32 and 64 bits:** the DSDT is the 64-bit address when not 0; when both are set and differ, ACPICA's `32/64X DSDT address mismatch in FADT` warns. The FACS used is the 32-bit one when set, ACPICA's default since some machines failed to resume from the other; both addresses are listed, even when equal, as Linux lists them (its check for duplicates is off at boot).
- **The PM timer:** its 32-bit port fills a zero 64-bit field, a mismatch or a width other than 32 bits warns in ACPICA's words; a hardware-reduced FADT has no fixed hardware and is not converted. The port is x86 Linux's: from revision 3 the 64-bit field if it is in I/O space, else none; before, the 32-bit port. The other register blocks (PM1, GPE) are uACPI's, phase 6.
- **What it logs:** after the tables, before the MADT, as Linux's `acpi_boot_init`: the legacy hardware missing at the debug level (`no legacy devices present`, `i8042 controller is absent` from revision 3, `not registering RTC platform device`, `probing for VGA not safe`), then `ACPI: PM-Timer IO Port: 0x608` (QEMU's q35).
- **Its version:** `fadtAtLeast` reads the revision and the minor version; the MADT's Online Capable bit holds from 6.3.

## The HPET's table

`hpetTableRead` (`acpi/hpet.h`), Linux's `acpi_parse_hpet`, pure: the block's ID, the base (a generic address, read by `acpiAddressAt`, which the FADT shares), the number, the minimum tick, the page protection. Refused, each in Linux's words: a table shorter than its 56 bytes, registers outside memory space (`HPET timers must be located in memory.`), a base of 0 (`HPET id: %#x base: %#lx is invalid`), and 0xfed0000000000000, which some firmware writes shifted, mended to 0xfed00000 only with `hpet=force`. Then `ACPI: HPET id: 0x8086a201 base: 0xfed00000` (QEMU's). The time system reads it, as its `hpet=` decides (`docs/architecture/time.md`).

## In the kernel

- **Mapping:** `memoryMapFirmware` (`src/init/memory.c`) maps through the kernel's `ioMap` write-back, as Linux maps the tables, and read-only, as the kernel never writes them (`docs/architecture/paging.md`). Our direct map holds RAM only, so ACPI's tables always get mappings of their own.
- **When:** `acpiStart` (`acpi/acpi.h`) runs right after the switch to the kernel's tables, before the buddy, as Linux reads the MADT in `setup_arch`: the cores are counted from it and memory's per-core room sized by them (`docs/architecture/smp.md`). Its lists come from the early allocator, whole pages kept for good (only its failures free, and those stay taken); once the buddy is up, `acpiUseMemory` hands it `kmalloc`, which later users such as the HPET's table get. The kernel's one list stays in `acpi.c` (`acpiKernelTables`); the MADT is read from it at once and kept for the IOAPIC and the other cores (`acpiKernelMadt`, nullptr without a MADT the kernel could read); the FADT's fields are `acpiKernelFadt`'s. After the MADT, Intel's DMAR is read for its flags alone, its x2APIC opt-out answered by `acpiX2apicOptOut` (`docs/architecture/apic.md`); a machine without one says nothing.
- **`acpi=`:** Linux's `force` (the default), `off` and `rsdt` (`docs/architecture/settings.md`). Without an RSDP (`ACPI: no RSDP from the boot loader: no ACPI tables`), refused tables, or `acpi=off`, the kernel runs on, as Linux runs on one core with the 8259 when ACPI is missing.

## Cost

Once at boot: the RSDP, the root table and each header mapped and unmapped, and 48 bytes a table in the list. A whole table is mapped only when it is used; the FADT once, into 80 bytes. The MADT costs a pass a kind of entry and 8-12 bytes an entry; each CPU is checked against those before it, n² steps for n CPUs, about 8 million for 4,096, under a millisecond. Nothing runs afterwards.
