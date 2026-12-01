# Exceptions and the interrupt table

Covers: `src/arch/gdt.c`, `src/arch/gdt.h`, `src/arch/idt.c`, `src/arch/idt.h`, `src/arch/interrupt_stubs.S`, `src/irq/exceptions.c`, `src/irq/exceptions.h`

How the kernel catches the CPU's exceptions: the GDT and TSS each core loads, the interrupt table, its entry stubs, and what the kernel does with each exception. Why this design and how Linux, the BSDs, Managarm, Asterinas and Haiku do it: `docs/research/INTERRUPTS.md`. Tests: `tests/gdt_test.c`, `tests/idt_test.c`.

## The GDT and TSS

- **Linux's layout to the entry** (`arch/gdt.h`): 16 entries; kernel code at 2 (selector `0x10`), kernel data at 3 (`0x18`), user 32-bit code, user data and user code at 4-6 (`0x23`, `0x2b`, `0x33`), the TSS at 8-9 (`0x40`). User programs see Linux's selectors in their registers, signal frames and ptrace, and the order is the one SYSRET needs. Entries 10-15 (LDT, TLS, the CPU and node number) stay empty until their system calls come.
- **The descriptors are Linux's values,** built from its flags (its desc_defs.h) by one function, its `GDT_ENTRY_INIT`: kernel code `00af9b000000ffff`, data `00cf93000000ffff`. Every segment is marked accessed already, so the CPU never writes to the GDT, which can then be made read-only.
- **The TSS** (`struct Tss`, the SDM's 104 bytes): the IST's seven stack tops for the worst faults, RSP0 once user mode comes. Its I/O map's base lies past its limit, Linux's `IO_BITMAP_OFFSET_INVALID`, so user port I/O faults. A core's GDT and TSS sit in one `struct CpuTables`, aligned to 256 bytes so the TSS never crosses a page, as Linux asserts.
- **Loaded first in `kernelMain`,** before anything else: Limine's GDT lies in memory the buddy takes back. `cpuTablesLoad` runs `lgdt`, reloads CS by a far return (`lretq`, as CS cannot be moved to), SS with the kernel's data, DS, ES, FS and GS with null (Linux's `DS: 0000 ES: 0000`), then `ltr`. The TSS's load marks it busy in the GDT, so it runs once per tables. The boot core's tables are static in `init/main.c`; the other cores get theirs with SMP.
- **At boot:** `boot: GDT: Linux's layout, kernel code 0x10, user code 0x33; TSS loaded`, checked by `boot-test`.

## The interrupt table

- **One table for every core,** a page of its own (`irq/exceptions.c`), loaded by `exceptionsStart` right after the GDT, so a fault from then on is caught. All 256 vectors are present interrupt gates (type 0xE), so interrupts are off when a handler starts, as in Linux and the BSDs; vectors 32-255 are "unexpected interrupt" until the APIC gives them work. Only 3 and 4 (int3, into) are at privilege 3, Linux's `SYSG` gates, so user code may raise them; any other `int n` from user code faults.
- **The gate** (`struct IdtGate`, `idtGate`): the SDM's 16 bytes, the handler's address split in three, the kernel's code selector, the IST's stack (none yet).

## The entry stubs

- **256 stubs** from one `.rept` in `arch/interrupt_stubs.S`, the kernel's first assembly, 16 bytes apart (`INTERRUPT_STUB_SIZE`), as Haiku's, so a vector's stub is found by arithmetic. Each pushes a 0 where the CPU pushes no error code, then its vector, and jumps to the common path.
- **The error-code vectors** (`EXCEPTION_ERROR_CODES`, `arch/idt.h`, read by the assembly and C alike): 8, 10-14, 17, 21, 29, 30, the SDM's and APM's list. Linux's mask leaves out 21 and 30, right only while CET and SEV are off.
- **The common path:** `cld`, then the 15 registers pushed in the reverse of `struct InterruptFrame`'s order, `interruptDispatch(frame)` called, the registers popped, the vector and error code dropped, `iretq`. The frame is Linux's `pt_regs` order with the vector beside the error code: 22 words, 176 bytes, so the stack stays 16-aligned for C without Linux's 8-byte alignment flag (the CPU aligns it before its push). From user mode the path will add `swapgs` and clear the registers against speculation, as Linux's.
- **Assembled into the Windows tests too,** never run: the tests read each stub's bytes, a `push $0` (`6a 00`) exactly where the CPU pushes no error code, then its vector's push. So the assembly holds no ELF-only directive.

## What an exception does

- **For now, every one is a panic** naming it, Linux's words (`exceptionName`, from Linux's traps.c; the SDM's where the Linux files read hold none): `invalid opcode, vector 6, error code 0, at ffffffff800012dc`. The call stack starts in `interruptDispatch`, so the faulting function is missing; the oops report replaces this.
- **At boot:** `boot: IDT: 256 interrupt gates, each vector its own stub`, checked by `boot-test`; `boot-invalid-opcode-test` runs `ud2` and checks the panic.
