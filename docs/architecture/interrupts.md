# Exceptions and the interrupt table

Covers: `src/arch/gdt.c`, `src/arch/gdt.h`, `src/arch/idt.c`, `src/arch/idt.h`, `src/arch/interrupt_stubs.S`, `src/irq/exceptions.c`, `src/irq/exceptions.h`

How the kernel catches the CPU's exceptions: the GDT and TSS each core loads, the interrupt table, its entry stubs, and what the kernel does with each exception. Why this design and how Linux, the BSDs, Managarm, Asterinas and Haiku do it: `docs/research/INTERRUPTS.md`. Tests: `tests/gdt_test.c`, `tests/idt_test.c`, `tests/exception_report_test.c`; the boot tests in `docs/architecture/boot-tests.md`.

## The GDT and TSS

- **Linux's layout to the entry** (`arch/gdt.h`): 16 entries; kernel code at 2 (selector `0x10`), kernel data at 3 (`0x18`), user 32-bit code, user data and user code at 4-6 (`0x23`, `0x2b`, `0x33`), the TSS at 8-9 (`0x40`). User programs see Linux's selectors in their registers, signal frames and ptrace, and the order is the one SYSRET needs. Entry 15 (`0x7b`) is no segment to use: its limit is the core's number, for `getcpu` (`vdso.md`). Entries 10-14 (LDT, TLS) stay empty until their system calls come.
- **The descriptors are Linux's values,** built from its flags (its desc_defs.h) by one function, its `GDT_ENTRY_INIT`: kernel code `00af9b000000ffff`, data `00cf93000000ffff`. Every segment is marked accessed already, so the CPU never writes to the GDT, which can then be made read-only.
- **The TSS** (`struct Tss`, the SDM's 104 bytes): the IST's seven stack tops for the worst faults, RSP0 the running thread's stack top, written at each switch (`syscalls.md`), or with page-table isolation the core's entry stack. Its I/O map's base lies past its limit, Linux's `IO_BITMAP_OFFSET_INVALID`, so user port I/O faults. A core's GDT and TSS sit in one `struct CpuTables`, a page with nothing else in it, as page-table isolation maps it in programs' tables (`docs/architecture/pti.md`); so the TSS never crosses a page, as Linux asserts.
- **Loaded first in `kernelMain`,** before anything else: Limine's GDT lies in memory the buddy takes back. `cpuTablesLoad` runs `lgdt`, reloads CS by a far return (`lretq`, as CS cannot be moved to), SS with the kernel's data, DS, ES, FS and GS with null (Linux's `DS: 0000 ES: 0000`), then `ltr`. The TSS's load marks it busy in the GDT, so it runs once per tables. Each core's tables are in its per-core copy (`coreTables`), the boot core's too.
- **At boot:** `boot: GDT: Linux's layout, kernel code 0x10, user code 0x33; TSS loaded`, checked by `boot-test`.

## The interrupt table

- **One table for every core,** a page of its own (`irq/exceptions.c`), read-only once the boot is done (below), loaded by `exceptionsStart` right after the GDT, so a fault from then on is caught. All 256 vectors are present interrupt gates (type 0xE), so interrupts are off when a handler starts, as in Linux and the BSDs; vectors 32-255 go to their handlers once the APIC is up (`docs/architecture/apic.md`), "unexpected interrupt" before. Only 3 and 4 (int3, into) are at privilege 3, Linux's `SYSG` gates, so user code may raise them; any other `int n` from user code faults.
- **The gate** (`struct IdtGate`, `idtGate`): the SDM's 16 bytes, the handler's address split in three, the kernel's code selector, the IST's stack (none yet).

## The entry stubs

- **256 stubs** from one `.rept` in `arch/interrupt_stubs.S`, the kernel's first assembly, 16 bytes apart (`INTERRUPT_STUB_SIZE`), as Haiku's, so a vector's stub is found by arithmetic. Each pushes a 0 where the CPU pushes no error code, then its vector, and jumps to the common path.
- **The error-code vectors** (`EXCEPTION_ERROR_CODES`, `arch/idt.h`, read by the assembly and C alike): 8, 10-14, 17, 21, 29, 30, the SDM's and APM's list. Linux's mask leaves out 21 and 30, right only while CET and SEV are off.
- **The NMI's own entry,** `nmiEntry`, in the same file: Linux's nested-NMI entry (`docs/architecture/nmi.md`), sharing the register pushes and pops with the common path (`PUSH_REGISTERS`, `POP_REGISTERS`, in `arch/asm.h` with the `syscall` entry's, `syscalls.md`).
- **The common path:** `cld`, then the 15 registers pushed in the reverse of `struct InterruptFrame`'s order, then by the saved CS's ring two ways. The frame is Linux's `pt_regs` order with the vector beside the error code: 22 words, 176 bytes, so the stack stays 16-aligned for C without Linux's 8-byte alignment flag (the CPU aligns it before its push).
  - **From user mode,** Linux's `error_entry`: `swapgs`, an LFENCE on CPUs needing it (the swapgs speculation attack; patched in at boot, `code-patching.md`), CLAC where SMAP is on (AC is the user's; patched in too), the registers cleared; an IST vector's frame (#DB, #MC) copied to the thread's stack top, Linux's `sync_regs`. Then `syscallEnterFromUser` (the time in user mode, `clock-calls.md`), `interruptDispatch`, the work before user mode and out by the `syscall` entry's `iret` (`syscalls.md`).
  - **From the kernel:** an LFENCE and CLAC, patched in likewise, the registers cleared; #DB, #DF and #MC, on their IST stacks, may have come where the user's GS is loaded (between `swapgs` and `sysret`), so GS's base is saved, the core's set from the IST stack's top word and put back after (Linux's `paranoid_entry`, by MSR as Linux without FSGSBASE); with isolation the page table too (`docs/architecture/pti.md`), and IBRS on older Intel CPUs (`speculation.md`). Then `interruptDispatch`, the registers popped, `iretq`.
- **A device's or another core's interrupt** runs its handler counted as a hard interrupt (Linux's `irq_enter`, `docs/architecture/sched.md`), so nothing in it switches threads; on the return to code that had interrupts on, a switch it asked for (the slice's timer) is made then, Linux's `irqentry_exit_cond_resched`. NMIs count as an NMI and a hard interrupt in `nmiDispatch`.
- **Assembled into the Windows tests too,** never run: the tests read each stub's bytes, a `push $0` (`6a 00`) exactly where the CPU pushes no error code, then its vector's push. So the assembly holds no ELF-only directive.

## What an exception does

A page fault at a user address, from user code or from a kernel copy past the reserved-bit and SMAP checks, first goes to the page fault hook (`exceptionsPageFault`, set by `exceptionsSetPageFault`), which may map the page and end it there, with interrupts back on while it does (`address-spaces.md`); `exceptionsHasFixup` tells it a kernel fault is a user copy's, which may wait for the space's lock. An exception in user code kills only its thread, by Linux's signal (`syscalls.md`); in the kernel every one but the NMI is fatal, unless it is a #PF or #GP at an instruction the exception table names, such as a user copy's, which goes on at its fixup (`exceptionsFixup`, `user-access.md`): `interruptDispatch` reads CR2 first, before anything could fault and change it, puts the log in panic mode (every line prints), writes Linux's oops lines (`exceptionReport`), then panics `Fatal exception`, Linux's `oops_end`. The NMI has its own entry and handling (`docs/architecture/nmi.md`); one reaching `interruptDispatch` came before that entry had its stack, and is ignored, as Linux ignores NMIs before its IDT is whole. A machine check goes to its handler once one is set (`exceptionsSetMachineCheck`, `docs/architecture/mce.md`), before CR4.MCE turns them on. `exceptionShowRegisters` writes the RIP line, the code, the registers and the call trace from the frame's `rbp` for a context that goes on (an NMI's IOCHK, an NMI backtrace), Linux's `show_regs`; for user code no trace, its frames being user memory.

```
BUG: kernel NULL pointer dereference, address: 0000000000000000
#PF: supervisor read access in kernel mode
#PF: error_code(0x0000) - not-present page
Oops: Oops: 0000 [#1]
RIP: 0010:runPanicTests+0x36/0x19c
Code: 67 03 00 01 0f 84 ... 48 8b 45 e8 <48> 8b 00 80 3d 1c 67 ...
RSP: 0018:ffffffff80433e90 EFLAGS: 00010046
RAX: 0000000000000000 RBX: 00003fff80000000 RCX: 000000000000001b
...
CR2: 0000000000000000 CR3: 000000000fe45000 CR4: 00000000000000a0
Kernel panic - not syncing: Fatal exception
```

- **A page fault's lines,** Linux's `show_fault_oops`, at the alert level: `BUG: kernel NULL pointer dereference` below the first page, else `BUG: unable to handle page fault for address:`; who and what (`supervisor`, `instruction fetch`, `write access` or `read access`); the error code and its reason in Linux's order: not present, reserved bit, protection key, RMP, else `permissions violation`. A refused fetch from a present page first says `kernel tried to execute NX-protected page - exploit attempt? (uid: 0)`, or `unable to execute userspace code (SMEP?)` in the user half: Linux reads the page's entry to tell them apart, the address's half says the same here.
- **The oops line,** Linux's `__die_header`: `Oops: <name>: <error code> [#1]`, a page fault named `Oops`, the rest by `exceptionName` (Linux's words from its traps.c, the SDM's where the Linux files read hold none). Linux's ` SMP` and ` PTI` after it are left out.
- **RIP,** Linux's `%pS`: the symbol holding RIP itself, as RIP is where the fault was; a return address is looked up less 1, a fault's never, so one on a function's first byte names that function. Offsets as `0x0`, as Linux's, not C's bare `0`.
- **The code around RIP,** Linux's `show_opcodes`: 42 bytes before, RIP's in angle brackets, 21 after; only when all 64 lie in the kernel's code (`panicCurrentSetup`'s bounds), as reading anywhere else could fault again. Otherwise `Code: Unable to access opcode bytes at 0x<address>.`
- **The registers,** Linux's `show_iret_regs` and `__show_regs`: SS:RSP and RFLAGS, the fifteen three a line, FS's and GS's bases and selectors, CS, DS, ES, CR0, CR2, CR3, CR4. At the default level, Linux's `KERN_DEFAULT`.
- **The call stack** starts at the faulting function's frame (`panicFrom(frame->rbp, ...)`), so its first entry is the faulting function's caller and neither the handler nor the entry's common path is in it; the RIP line names the faulting function itself. The common path has an ELF symbol, so a walk through it would say so.
- **At boot:** `boot: IDT: 256 interrupt gates, each vector its own stub`, checked by `boot-test`. `boot-invalid-opcode-test` runs `ud2`: the oops, `<0f> 0b` at RIP, the call stack from `kernelMainOnOwnStack`, and neither `interruptCommon` nor `interruptDispatch` in it (`--reject`). `boot-null-read-test` reads address 0: the three page-fault lines and CR2 0.

## The IST's stacks

- **Four stacks a core,** Linux's: #DF, NMI, #DB and #MC each on its own 8 KiB (`EXCEPTION_STACK_SIZE`, Linux's `EXCEPTION_STKSZ`), in Linux's IST order 1-4 (`IST_DOUBLE_FAULT` and the rest, `arch/idt.h`). They come when the stack in use may be the broken thing: a #DF from an overflow, an NMI or machine check at any moment.
- **From vmalloc,** by `exceptionsStartStacks` right after memory is up (`init/main.c`): vmalloc leaves an unmapped guard page after every range, so below any range lies another's guard page or free space, and an IST stack's overflow faults too. All four are had before anything changes; failing that, they are freed, `-ENOMEM`, and the boot panics. `exceptionsMakeStacks` makes another core's into its TSS; only the boot core moves the gates, once, before the table is sealed.
- **Zeroed** (`vzalloc`): the NMI's entry keeps a flag on its stack that must start clear.
- **The core's GS base in each stack's top word,** the TSS's stack start 16 bytes below it (`IST_TOP_RESERVE`), as FreeBSD keeps its pcpu atop its NMI stack: an entry that cannot trust GS finds the core's there, where Linux reads its CPU number by RDPID or a GDT limit (the test laptop's Kaby Lake lacks RDPID). Written before any core uses the stacks; the entries trust it once the boot core's gates are on them (`entryIstGs`).
- **The order matters:** each stack's top goes into the TSS first, then its gate is moved onto it (`idtSetStack`). A gate naming an empty slot would load RSP with 0. The NMI's gate moves to its own entry, `nmiEntry`, at the same time (`idtSetGate`): one 8-byte store of the gate's low half, target and stack together, so an NMI never takes half a gate; the top half, the address's top 32 bits, is the same for all the kernel's code. Until then, from `exceptionsStart` to here, every gate runs on the stack it came in on, as Linux's early IDT; a boot stack overflow that early still resets the machine.
- **At boot:** `boot: IST: #DF, NMI, #DB, #MC each on its own 8 KiB stack, a guard page below it`, checked by `boot-test`.

## Stack overflows

- **Watched stacks** (`exceptionsWatchStack`), per core, as an overflow faults on its own core: its task stack as `TASK` (the boot stack from `KernelMemory`, another core's from its start; the running thread's in its place at each switch, `exceptionsWatchTask`, `docs/architecture/sched.md`), its IST stacks as `#DF`, `NMI`, `#DB`, `#MC`, Linux's names, read back from its TSS (`exceptionsWatchStacks`); room for 8 a core (`EXCEPTION_STACKS_WATCHED`). They bound the call trace's walk too: `exceptionsStackTop` gives the top of this core's stack holding a frame (`exceptionStackOf`), 0 for none, so a walk on any core stays in its own stack (`docs/architecture/log.md`).
- **A #DF or #PF whose CR2 lies in a watched stack's guard page** (`exceptionGuardHit`, the page below its bottom) is an overflow: the CPU could not push a #PF's frame on a full stack and raised a #DF, on its own stack. Linux's `handle_stack_overflow`: `BUG: TASK stack guard page was hit at <address> (stack is <bottom>..<top>)`, the oops as `stack guard page` with error code 0 and no page fault's lines, then `Kernel panic - not syncing: TASK stack guard hit`. A #DF elsewhere says `PANIC: double fault, error_code: 0x0`, Linux's, and dies as `double fault`.
- **`boot-stack-overflow-test`** recurses 256 bytes a call into the boot stack's guard page: the BUG line, RIP in `overflowStack`, the panic. With the #DF's gate left off its IST stack, or its stack's top set to its bottom, QEMU resets and closes: the test fails.

## The table read-only

- **The interrupt table is `RO_AFTER_INIT`** (`arch/sections.h`, `docs/architecture/paging.md`): written while the kernel starts (filled, loaded, then the IST's gates moved onto their stacks), read-only from `memoryProtectAfterInit` on, as Linux's: a stray or hostile write cannot point an exception elsewhere. Gates never change after boot: interrupts from devices will reach their handlers through tables of their own, behind the same 256 stubs.
- **Not hidden yet:** Linux also maps it at a fixed address of its own, so `sidt` does not tell user code where the kernel is; that belongs with KASLR (the roadmap). UMIP, where the CPU has it, already stops `sidt` in user mode.
- **`boot-idt-write-test`** writes to the table where `sidt` says it is: a page fault, `error_code(0x0003) - permissions violation`, the page present but not writable.
