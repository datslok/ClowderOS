# Exceptions and the interrupt table

Covers: `src/arch/gdt.c`, `src/arch/gdt.h`

How the kernel catches the CPU's exceptions: the GDT and TSS each core loads, and (as the stages land) the interrupt table, its entry stubs and the report a kernel fault prints. Why this design and how Linux, the BSDs, Managarm, Asterinas and Haiku do it: `docs/research/INTERRUPTS.md`. Tests: `tests/gdt_test.c`.

## The GDT and TSS

- **Linux's layout to the entry** (`arch/gdt.h`): 16 entries; kernel code at 2 (selector `0x10`), kernel data at 3 (`0x18`), user 32-bit code, user data and user code at 4-6 (`0x23`, `0x2b`, `0x33`), the TSS at 8-9 (`0x40`). User programs see Linux's selectors in their registers, signal frames and ptrace, and the order is the one SYSRET needs. Entries 10-15 (LDT, TLS, the CPU and node number) stay empty until their system calls come.
- **The descriptors are Linux's values,** built from its flags (its desc_defs.h) by one function, its `GDT_ENTRY_INIT`: kernel code `00af9b000000ffff`, data `00cf93000000ffff`. Every segment is marked accessed already, so the CPU never writes to the GDT, which can then be made read-only.
- **The TSS** (`struct Tss`, the SDM's 104 bytes): the IST's seven stack tops for the worst faults, RSP0 once user mode comes. Its I/O map's base lies past its limit, Linux's `IO_BITMAP_OFFSET_INVALID`, so user port I/O faults. A core's GDT and TSS sit in one `struct CpuTables`, aligned to 256 bytes so the TSS never crosses a page, as Linux asserts.
- **Loaded first in `kernelMain`,** before anything else: Limine's GDT lies in memory the buddy takes back. `cpuTablesLoad` runs `lgdt`, reloads CS by a far return (`lretq`, as CS cannot be moved to), SS with the kernel's data, DS, ES, FS and GS with null (Linux's `DS: 0000 ES: 0000`), then `ltr`. The TSS's load marks it busy in the GDT, so it runs once per tables. The boot core's tables are static in `init/main.c`; the other cores get theirs with SMP.
- **At boot:** `boot: GDT: Linux's layout, kernel code 0x10, user code 0x33; TSS loaded`, checked by `boot-test`.
