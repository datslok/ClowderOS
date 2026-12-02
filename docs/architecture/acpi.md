# ACPI's tables

Covers: `src/acpi/tables.c`, `src/acpi/tables.h`, `src/acpi/acpi.c`, `src/acpi/acpi.h`

How the kernel finds and reads the firmware's description of the machine: the RSDP the loader hands over, the root table, and each table's header, read by our own code and logged as Linux logs them. Why this design, and how Linux, FreeBSD, Managarm, Asterinas and SerenityOS do it: `docs/research/ACPI.md`. uACPI, which runs the tables' bytecode, comes in phase 6. Tests: `tests/acpi_tables_test.c`; the boot tests in `docs/architecture/boot.md`.

## Reading the tables

`acpiTablesRead` (`acpi/tables.h`) takes the RSDP's physical address and a `struct AcpiMemory`: map and unmap for firmware memory, allocate and free for the list. The kernel passes `ioMap` and `kmalloc`; the tests pass fake memory that counts every map, so each test checks every map was undone and every block freed.

- **The RSDP:** its 36 bytes copied out, then checked as ACPICA's `acpi_tb_validate_rsdp`: the signature `"RSD PTR "`, the checksum over its first 20 bytes, and from revision 2 the extended checksum over all 36. Any failure refuses it (`ACPI: RSDP at <address> refused: <reason>`), and the kernel runs on without ACPI. Revision 0 is ACPI 1.0's 20 bytes, so what follows is never read.
- **The root table:** the XSDT when the RSDP's revision is 2 or more and it names one, as the spec asks; the RSDT otherwise, or with `acpi=rsdt`. A refused XSDT falls back to the RSDT when the firmware gave one (`ACPI: XSDT at <address> refused: <reason>; using the RSDT`), where ACPICA has no fallback and Linux keeps a list of machines with broken XSDTs.
- **Root checks:** its signature, a length with room for one entry at least and at most `ACPI_TABLE_SIZE_MOST` (16 MiB, so a garbage length cannot map gigabytes). The entries a length holds are rounded down, as uACPI; XSDT entries are only 4-aligned, so each is copied out, never read in place.
- **Each entry:** a null entry is skipped, as ACPICA. Otherwise its 36-byte header is mapped, copied into `struct AcpiHeader` and unmapped; a length shorter than the header or past the roof drops it with a warning (`ACPI: [SSDT] at <address> dropped: <reason>`), as does a header that cannot be mapped. The rest are kept in the root table's order in `tables->list`.
- **Checksums only warn,** as Linux, FreeBSD and uACPI: `ACPI BIOS Warning (bug): Incorrect checksum in table [XSDT] - 0xNN, should be 0xNN`, the byte the table should hold. The root's is checked as it is read, each table's at its first `acpiTableMap`, as Linux and uACPI check on first use; `checked` keeps it to one warning.

## What it logs

Linux's lines (`acpi_tb_print_table_header`), at the info level with the `ACPI: ` prefix: the RSDP first, then the root table, then each table in the root's order. QEMU under OVMF:

```
ACPI: RSDP 0x000000000F77E014 000024 (v02 BOCHS )
ACPI: XSDT 0x000000000F77D0E8 000054 (v01 BOCHS  BXPC     00000001      01000013)
ACPI: FACP 0x000000000F779000 0000F4 (v03 BOCHS  BXPC     00000001 BXPC 00000001)
ACPI: APIC 0x000000000F778000 000078 (v03 BOCHS  BXPC     00000001 BXPC 00000001)
```

- **Fields:** signature, physical address, length, revision, OEM ID, OEM table ID, OEM revision, creator ID and revision; the RSDP's length is 20 before revision 2. A character that does not print shows as `?` and a 0 ends the field, ACPICA's `acpi_tb_fix_string`.
- **Not printed:** Linux's `Reserving <table> table memory` lines. Linux reserves the tables in memblock; here they lie in ACPI memory the buddy never takes (`docs/architecture/memory.md`), so there is nothing to reserve.

## Using a table

- `acpiTableFind(tables, "APIC", 0)`: the instance-th table with a signature, as Linux's `acpi_get_table`; nullptr if there is none.
- `acpiTableMap` maps it whole for reading and checks its checksum at the first map; `acpiTableUnmap` takes the mapping back.

## In the kernel

- **Mapping:** `memoryMapFirmware` (`src/init/memory.c`) maps through the kernel's `ioMap` write-back, as Linux maps the tables, and read-only, as the kernel never writes them (`docs/architecture/paging.md`). Our direct map holds RAM only, so ACPI's tables always get mappings of their own.
- **When:** `acpiStart` (`acpi/acpi.h`) runs once `kmalloc` is up, after the data read-only after init is protected. The kernel's one list stays in `acpi.c` (`acpiKernelTables`), for the MADT and FADT that read it next.
- **`acpi=`:** Linux's `force` (the default), `off` and `rsdt` (`docs/architecture/settings.md`). Without an RSDP (`ACPI: no RSDP from the boot loader: no ACPI tables`), refused tables, or `acpi=off`, the kernel runs on, as Linux runs on one core with the 8259 when ACPI is missing.

## Cost

Once at boot: the RSDP, the root table and each header mapped and unmapped, and 48 bytes a table in the list. A whole table is mapped only when it is used. Nothing runs afterwards.
