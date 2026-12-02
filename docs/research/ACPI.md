# ACPI's tables and uACPI

How the kernel finds and reads the firmware's description of the machine (the RSDP, the root table, the MADT, the FADT), how strictly to check it, and when uACPI runs the firmware's bytecode. From the ACPI 6.5 spec, Linux, FreeBSD, Managarm, Asterinas, SerenityOS, uACPI and QEMU. Written Dec 2, 2026.

Tags: **[read]** is stated in a source, **[inf]** is our inference, **[unverified]** was recalled or summarised, not read in the source itself.

## Sources

- ACPI 6.5, chapter 5 (uefi.org answered 403; read through the Wayback Machine's 2025 copy): sections 5.2.5 (RSDP), 5.2.6 (header), 5.2.8 (XSDT), 5.2.9 (FADT), 5.2.12 (MADT).
- Linux (github.com/torvalds/linux, master, Dec 2026): `drivers/acpi/tables.c`, `osl.c`, `sysfs.c`; `drivers/acpi/acpica/tbprint.c`, `tbutils.c`, `tbxfroot.c`, `tbfadt.c`, `tbinstal.c`, `tbdata.c`, `utcksum.c`; `include/acpi/acoutput.h`, `acconfig.h`, `acpi_io.h`; `arch/x86/kernel/acpi/boot.c`, `setup.c`, `cpu/topology.c`, `apic/io_apic.c`, `apic/apic.c`; `mm/early_ioremap.c`. Commits a74fabfbd1b7, ec9aedb2aa1a, d5a10b976ecb, 0141978ae75b, aa06e20f1be6, c6a1fd910d1b.
- FreeBSD (main): `sys/x86/acpica/madt.c`, `sys/amd64/acpica/acpi_machdep.c`.
- Managarm (2a807f4, Dec 1 2026): `kernel/thor/meson.build`, `kernel/thor/system/acpi/glue.cpp`, `madt.cpp`; `kernel/eir/system/acpi/acpi.cpp`; `sif/src/acpi/mod.rs`, `ec.rs`.
- Asterinas (main): `ostd/src/arch/x86/boot/smp.rs`, `irq/chip/mod.rs`; the rust-osdev `acpi` crate.
- SerenityOS (master): `Kernel/Firmware/ACPI/Parser.cpp`, `Kernel/Arch/x86_64/Interrupts/APIC.cpp`.
- uACPI 7.0.0 (c0edece, Oct 16 2026): `include/uacpi/kernel_api.h`, `uacpi.h`, `tables.h`, `acpi.h`, `platform/config.h`; `source/tables.c`, `uacpi.c`, `event.c`, `interpreter.c`; `tests/`. Astral's `kernel-src/io/acpi/glue.c`, `acpi.c`.
- QEMU (master): `hw/i386/acpi-build.c`, `hw/acpi/acpi-common.c`, `aml-build.c`.
- Limine's protocol (`external/limine-protocol/PROTOCOL.md`): the RSDP request, base revisions 3 and 4.

## Finding the tables

- **The RSDP** comes from Limine's RSDP request. From base revision 4 on (we ask for 6) its address is in Limine's direct map, and every ACPI table lies in ACPI-reclaimable, ACPI NVS or reserved-mapped memory [read]. Our direct map holds RAM only (`docs/architecture/paging.md`), so the tables need mappings of their own [inf].
- **Layout** (5.2.5.3): `"RSD PTR "`, a checksum over the first 20 bytes, OEM ID (6), revision, the RSDT's 32-bit address; from revision 2 also a length, the XSDT's 64-bit address and an extended checksum over the whole 36 bytes [read]. Revision 0 is ACPI 1.0 and only 20 bytes long [read].
- **Root table:** "An ACPI-compatible OS must use the XSDT if present" (5.2.8) [read]. ACPICA and uACPI take the XSDT when the revision is above 1 and its address is not 0, the RSDT otherwise; Linux's `acpi=rsdt` forces the RSDT [read]. A bad XSDT does not fall back to the RSDT in ACPICA [read]; Linux has a DMI quirk list for broken XSDTs [read].
- **Entries:** 32-bit (RSDT) or 64-bit (XSDT) addresses after the 36-byte header; XSDT entries are only 4-byte aligned, so they are read unaligned; null entries are skipped; a root table shorter than its header and one entry is refused [read].
- **The common header** (5.2.6, 36 bytes): signature, length (header included), revision, checksum (the whole table sums to 0), OEM ID, OEM table ID, OEM revision, creator ID and revision [read]. An unknown signature is ignored [read].
- **QEMU:** its own tables have a revision 0 RSDP and only an RSDT; under OVMF, edk2 reinstalls every table and builds its own revision 2 RSDP with an XSDT [read]. Tables: FACP (revision 3, 244 bytes), APIC, HPET, MCFG, WAET, the DSDT and FACS through the FADT [read].

## How strict

- **Checksums only warn** in Linux, FreeBSD and uACPI: Linux prints `ACPI BIOS Warning (bug): Incorrect checksum in table [%4.4s] - 0x%2.2X, should be 0x%2.2X` and uses the table; `ACPI_CHECKSUM_ABORT` defaults to false [read]. The FADT's checksum is computed and ignored on purpose, and FACS has none [read]. The RSDP's checksums are enforced [read]. Asterinas's crate refuses a table with a bad checksum [read].
- **Lengths are where parsers break.** Linux refuses a MADT entry running past the table or shorter than its struct (`BAD_MADT_ENTRY`) [read]. Managarm, SerenityOS and the `acpi` crate have no guard for a zero-length entry, an endless loop [read for Managarm and Serenity; inf for the crate].
- **Plan:** every length and offset checked as untrusted input, always; a structural fault refuses that table with a warning naming it. A bad checksum warns, as Linux, and the table is used: refusing it would leave real machines with buggy firmware without their cores, where every other kernel runs [inf].

## Mapping and memory

- Linux maps the tables write-back, never uncached: `early_memremap` with `FIXMAP_PAGE_NORMAL` early, `kmap` or `ioremap_cache` later [read]. ACPI-reclaimable memory is never given back on x86 [read].
- **Plan:** through `ioMap` with `PAGE_TYPE_WRITE_BACK`, read-only, as the kernel never writes a static table (FACS, which firmware and AML do write, waits for uACPI) [inf]. Each table's header is mapped to log it, and a table is kept mapped only when it is read [inf].

## The MADT

- **Header** (5.2.12): the local APIC's 32-bit address, flags (bit 0, PCAT_COMPAT: two 8259s present, masked once the APIC is on), entries from byte 44, each starting with its type and length [read].
- **Entries used now:**

| Type | Name | Length | Fields |
|---|---|---|---|
| 0 | Local APIC | 8 | ACPI UID u8, APIC ID u8, flags u32 |
| 1 | I/O APIC | 12 | ID u8, reserved, address u32, GSI base u32 |
| 2 | Interrupt source override | 10 | bus u8 (0, ISA), source IRQ u8, GSI u32, flags u16 |
| 3 | NMI source | 8 | flags u16, GSI u32 |
| 4 | Local APIC NMI | 6 | UID u8 (0xff: every CPU), flags u16, LINT u8 |
| 5 | Local APIC address override | 12 | reserved u16, address u64 |
| 9 | Local x2APIC | 16 | reserved u16, x2APIC ID u32, flags u32, UID u32 |
| 0xa | Local x2APIC NMI | 12 | flags u16, UID u32, LINT u8, reserved |

- **Others:** 6-8 are IA-64, 0xb-0xf ARM's GIC, 0x10 the multiprocessor wakeup, 0x11-0x17 LoongArch, 0x18-0x7f reserved and skipped, 0x80-0xff OEM [read].
- **CPU flags:** bit 0 Enabled; bit 1 Online Capable (ACPI 6.3, MADT revision 5): disabled now, can be enabled later. Both clear: "OSPM shall ignore the contents" [read]. Linux trusts bit 1 only when the FADT says 6.3 or newer, as 6.2b firmware wrote MADT revision 45 [read].
- **Hypervisors:** QEMU lists every possible CPU and marks the absent ones disabled, for hotplug; Linux counts disabled entries as hotplug CPUs under a hypervisor [read].
- **x2APIC entries:** APIC IDs below 255 in type 0, 255 and above in type 9 (a compatibility note in 6.5) [read]. Linux ignores LAPIC ID 0xff and x2APIC ID 0xffffffff, and ignores x2APIC entries under 0xff when any usable LAPIC entry exists (an Ivy Bridge-EP MADT listed each CPU twice) [read]. CPUs are taken in MADT order, the boot CPU first [read].
- **Desktop boards** list extra CPUs for bigger chips the socket takes (Linux aa06e20f1be6) [read]; how many a given board lists is seen only on it.
- **Interrupt flags** (MPS INTI): polarity bits 0-1 (conforming, high, reserved, low), trigger bits 2-3 (conforming, edge, reserved, level); conforming on ISA is edge, active high [read]. Linux refuses `bus_irq` 16 and above, forces IRQ 0 to edge, and warns of reserved flags [read]. QEMU: IRQ 0 to GSI 2, and IRQs 5, 9, 10, 11 level, active high [read]. Zen laptops need the IRQ 1 override honoured (c6a1fd910d1b) [read].
- **No MADT or a broken one:** Linux disables ACPI's interrupt setup and runs on one CPU with the 8259; it never panics [read].

## The FADT

- Revision at 8, minor version at 131; "the FADT revision value is unreliable. Only the length can be trusted" (ACPICA) [read]. Lengths: 116 (v1), 132 (v2), 244 (v3, v4), 268 (v5), 276 (v6) [read; the sizes are the agent's arithmetic from the offsets].
- **Now:** the DSDT and FACS addresses, SCI_INT (46), IAPC_BOOT_ARCH (109: legacy devices, 8042, VGA not present, MSI not supported, ASPM, CMOS RTC not present), flags (112; bit 20 HW_REDUCED_ACPI), the PM timer's block, the reset register [read].
- **32 and 64 bits:** the X_ field wins when not 0; when both are set and differ Linux warns `32/64X %s address mismatch in FADT: ...` and uses the 64-bit one [read]. A short FADT is read as zeros past its length, as ACPICA copies it into a full-size zeroed one [read].
- **Read again for stage 3** (Linux master, Dec 2 2026: `tbfadt.c`, `tbdata.c`, `tbinstal.c`, `utcksum.c`, `acpixf.h`, `actbl.h`, `drivers/acpi/tables.c`, x86 `boot.c`): `acpi_tb_parse_fadt` runs as the root's list reaches the FADT and installs the DSDT, then the 32-bit FACS and the X FACS, each when not 0 [read]. The duplicate check runs only with table validation, which Linux turns off at boot (`Early table checksum verification disabled`, `acpi_force_table_verification` turns it on), so equal FACS addresses are both listed [read]. `acpi_gbl_use32_bit_facs_addresses` is TRUE (kernel.org bug 74021: resume failed from the 64-bit FACS) [read]. `acpi_gbl_use_default_register_widths` is TRUE: a register block whose width differs from its default warns `Invalid length for FADT/%s` and is set to it [read]. A FADT longer than ACPI 6.1's 276 bytes warns and is truncated; up to 132 bytes the boot flags are cleared [read]. A hardware-reduced FADT skips the register conversion [read]. x86's `FADT2_REVISION_ID` is 3: from it Linux reads the 8042 bit and the PM timer's X field, which must be in I/O space [read]. `acpi_ut_verify_checksum` skips FACS and S3PT [read].

## What Linux prints

- Every table: `ACPI: %-4.4s 0x%016llX %06X (v%.2d %-6.6s %-8.8s %08X %-4.4s %08X)`, the RSDP `ACPI: RSDP 0x... %06X (v%.2d %-6.6s)`, FACS without the brackets; unprintable characters as `?`; the DSDT and FACS right after the FACP [read]. Then `ACPI: Reserving %4s table memory at [mem 0x%llx-0x%llx]` for each [read].
- MADT entries, info level: `INT_SRC_OVR (bus %d bus_irq %d global_irq %d %s %s)`, `NMI_SRC (...)`, `LAPIC_NMI (acpi_id[0x%02x] %s %s lint[0x%x])`, `X2APIC_NMI (...)`, `LAPIC_ADDR_OVR (address[0x%llx])`, polarity `dfl high res low`, trigger `dfl edge res level`; debug level: `LAPIC (...)`, `X2APIC (...)`, `IOAPIC (...)`, `Local APIC address 0x%08x` [read]. Grouped by type, in Linux's order of passes [read].
- Then `ACPI: Using ACPI (MADT) for SMP configuration information`, `ACPI: PM-Timer IO Port: %#x`, `ACPI: HPET id: %#x base: %#lx` and `CPU topo: Allowing %u present CPUs plus %u hotplug CPUs` [read]. `IOAPIC[%d]: apic_id %d, version %d, ...` needs the IOAPIC's version register, so it belongs to the IOAPIC's step [inf].
- **Settings:** `acpi=off|rsdt|strict|noirq|...`, `acpi_apic_instance=`, `acpi_force_32bit_fadt_addr`, `acpi_force_table_verification`, `noapic`, `nolapic`, `possible_cpus=`, `nr_cpus=` [read]. `disable_cpu_apicid=` is gone from master [read].
- **Later, `/sys/firmware/acpi/tables/`:** one 0400 file a table by signature, every instance numbered when there are several (`SSDT1`, `SSDT2`), `data/` and `dynamic/` [read].

## uACPI: when

- **7.0.0** (Oct 16 2026), MIT; tags unsigned and no release files, so the pin is our own SHA-256 [read]. 18 `.c` files, 25,761 lines, compiled whole in every mode; headers need only `stdbool.h`, `stdint.h`, `stddef.h`, `stdarg.h`; `mem*` from the kernel [read].
- **Table-only ("barebones") mode** needs 4 functions (the RSDP, map, unmap, log) [read]. Managarm's kernel uses only this and runs the AML in a user-space server [read].
- **Full mode** needs about 43: allocation, port I/O, PCI configuration, a strictly rising clock, stall and sleep, semaphores that may sleep, spinlocks, interrupt-safe signalling, the SCI's interrupt handler, deferred work on CPU 0 [read]. `uacpi_namespace_load` runs the AML and installs the SCI handler [read]. AML `While` loops time out by the clock: a frozen clock never times out [read]. 7.0.0 replaced mutexes and events with one semaphore; 6.x glue (Astral, the OSDev wiki) is out of date [read].
- **Order** (Astral, Managarm's sif): initialize, namespace load, `_PIC` (the interrupt model), namespace initialize, then GPEs [read].
- **Tests:** a Windows-buildable runner, 105 ASL cases, and real DSDTs from UltraOS's dump collection [read].
- **Plan:** our own code reads the static tables now (the decision of Nov 25); uACPI's table mode would duplicate it. uACPI in full needs the IOAPIC, the clock, real sleeping semaphores (threads, phase 4) and PCI configuration (phase 6); its uses (PCI interrupt routing by `_PRT`, power off, the laptop's embedded controller, sleep) start with PCI. So it moves to phase 6, before PCI enumeration, where every function it needs exists and none is a stand-in [inf].

## Cost

Tables are read once at boot: headers mapped and unmapped, the MADT and FADT parsed into our own structs, the time and memory growing with the tables and MADT entries the firmware lists; nothing at run time [inf].
