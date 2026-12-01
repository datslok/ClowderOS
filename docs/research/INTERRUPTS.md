# Exceptions, the interrupt table and the GDT

How the kernel catches the CPU's exceptions and reports them: the GDT and TSS, the interrupt table (IDT), the entry stubs, the separate stacks for the worst faults, and what a kernel fault prints. From Linux, FreeBSD, OpenBSD, Managarm, Asterinas, Haiku, the Intel SDM and AMD's APM. Written Dec 1, 2026, before the code.

Tags: **[read]** is stated in a source, **[inf]** is our inference, **[unverified]** was recalled or summarised, not read in the source itself.

## Sources

- Linux (github.com/torvalds/linux, master, Dec 2026): `arch/x86/kernel/idt.c`, `head_64.S`, `traps.c`, `dumpstack.c`, `process_64.c`, `cpu/common.c`; `arch/x86/entry/entry_64.S`, `calling.h`; `arch/x86/include/asm/idtentry.h`, `segment.h`, `ptrace.h`, `desc.h`, `processor.h`, `page_64_types.h`, `cpu_entry_area.h`, `trap_pf.h`; `arch/x86/mm/fault.c`, `cpu_entry_area.c`; `drivers/misc/lkdtm/perms.c`; `arch/x86/Makefile`; `Documentation/arch/x86/kernel-stacks.rst`.
- FreeBSD (freebsd-src, main): `sys/amd64/amd64/machdep.c`, `exception.S`, `trap.c`; `sys/x86/include/segments.h`, `frame.h`; `sys/amd64/include/intr_machdep.h`.
- OpenBSD (src, master): `sys/arch/amd64/amd64/machdep.c`, `trap.c`, `cpu.c`; `include/segments.h`, `cpu_full.h`.
- Managarm (master): `kernel/thor/arch/x86/ints.cpp`, `stubs.S`, `cpu.cpp`, `thor-internal/arch/cpu.hpp`; `kernel/thor/generic/main.cpp`, `kernel-stack.hpp`.
- Asterinas (main): `ostd/src/arch/x86/trap/gdt.rs`, `idt.rs`, `trap.S`, `mod.rs`; `ostd/src/mm/fault/mod.rs`.
- Haiku (master): `src/system/kernel/arch/x86/64/descriptors.cpp`, `interrupts.S`; `arch/x86/arch_int.cpp`, `arch_cpu.cpp`; `headers/private/kernel/arch/x86/64/descriptors.h`.
- Intel SDM vol. 3 (Sept 2026 edition): chapter 7, interrupts and exceptions (chapter 6 in older editions); chapter 10, task management. AMD APM vol. 2 rev. 3.38: chapter 8.
- Limine's protocol (`external/limine-protocol/PROTOCOL.md`); GCC's manual, x86 function attributes.
- The OSDev wiki's pages answered 403 and were not read.

## What Limine leaves us

- **Its GDT:** null, 16-bit code and data, 32-bit code and data, 64-bit code (0x28) and data (0x30), in bootloader-reclaimable memory [read]. So we load our own before that memory goes to the buddy [inf].
- **No IDT:** "The IDT is in an undefined state. Executable must load its own." [read]. Interrupts and the direction flag are off on entry [read].
- **No TSS** [read, by omission]. Without one there is no IST, so today a fault on a broken stack resets the machine [inf].

## The exceptions (SDM table 7-1, APM 8.2)

| Vector | Name | Kind | Error code |
|---|---|---|---|
| 0 | #DE divide error | fault | |
| 1 | #DB debug | fault or trap | |
| 2 | NMI | interrupt | |
| 3 | #BP breakpoint | trap | |
| 4 | #OF overflow | trap | |
| 5 | #BR bound range | fault | |
| 6 | #UD invalid opcode | fault | |
| 7 | #NM device not available | fault | |
| 8 | #DF double fault | abort | yes, always 0 |
| 9 | coprocessor segment overrun (reserved) | fault | |
| 10 | #TS invalid TSS | fault | yes |
| 11 | #NP segment not present | fault | yes |
| 12 | #SS stack segment | fault | yes |
| 13 | #GP general protection | fault | yes |
| 14 | #PF page fault | fault | yes |
| 16 | #MF x87 error | fault | |
| 17 | #AC alignment check | fault | yes |
| 18 | #MC machine check | abort | |
| 19 | #XM SIMD error | fault | |
| 20 | #VE virtualisation (Intel) | fault | |
| 21 | #CP control protection (CET) | fault | yes |
| 28 | #HV hypervisor injection (AMD) | | |
| 29 | #VC VMM communication (AMD SEV-ES) | fault | yes |
| 30 | #SX security (AMD) | | yes |

- 15, 22-27 and 31 are reserved [read].
- **Error codes:** {8, 10-14, 17, 21, 29, 30} [read, SDM and APM]. Linux's `EXCEPTION_ERRCODE_MASK` (0x20027d00) leaves out 21 and 30, and Asterinas and Haiku leave out 21: harmless only while CET and SEV are off [read; inf].
- **`int n` pushes no error code,** even to vector 13 or 14 (SDM 7.13) [read]. With every gate but 3 and 4 at DPL 0, only the kernel itself could do that [inf].
- **The page fault's error code:** bit 0 protection (clear: not present), 1 write, 2 user, 3 reserved bit, 4 instruction fetch, 5 protection key, 6 shadow stack, 15 SGX, 31 RMP (AMD); the address in CR2 [read].
- **What turns into a #DF:** a contributory fault (0, 10-13, 21) during another, or a #PF during a #PF or contributory one (SDM table 7-5) [read]. A kernel stack overflowing into its guard page: the CPU cannot push the #PF's frame, so it raises #DF, and CR2 still holds the guard page's address [read, Linux's `exc_double_fault`, quoting the SDM].

## The hardware's side

- **The 64-bit gate, 16 bytes:** offset 15:0, selector, IST in bits 2:0 of byte 4, type in byte 5 bits 3:0 (0xE interrupt gate, 0xF trap gate), DPL bits 6:5, present bit 7, offset 31:16, offset 63:32, 4 reserved bytes (SDM figure 7-8, APM 8.9.4) [read]. The IDT's limit is its size less 1 [read].
- **The frame:** the CPU aligns RSP down to 16 bytes, then pushes SS, RSP, RFLAGS, CS, RIP and the error code if any; always SS:RSP in 64-bit mode [read]. `iretq` pops the five; the handler removes the error code itself [read].
- **The gates differ only in IF:** an interrupt gate clears it, a trap gate does not (SDM 7.12.1.3) [read].
- **IST:** a non-zero 3-bit index in the gate loads RSP from the TSS's IST1-7 unconditionally, even with no privilege change (SDM 7.14.5) [read]. "Allows specific interrupts (such as NMI, double-fault, and machine-check) to always execute on a known good stack" [read].
- **The 64-bit TSS, 104 bytes:** RSP0-2 at 4, 12, 20; IST1-7 at 36-84; the I/O map's base at 102 [read]. Its GDT descriptor takes 16 bytes, type 9 (available) or 0xB (busy); `ltr` sets busy, so the GDT must be writable when it runs [read].
- **NMIs** are blocked until the next `iret` starts, even one that then faults (SDM 7.7.2) [read].

## Linux

- **GDT:** 16 entries; 1 kernel 32-bit code, **2 kernel code (0x10)**, 3 kernel data (0x18), 4 user 32-bit code (0x23), 5 user data (0x2b), 6 user code (0x33), 8-9 the TSS (0x40), 10-11 LDT, 12-14 TLS, 15 CPU and node number (0x7b) [read]. The order is SYSRET's: user data between the 32- and 64-bit user code [read].
- **The user selectors are part of the interface:** user code sees 0x33, 0x2b and 0x23 in its registers, signal frames and ptrace [inf; that Wine switches to 0x23 for 32-bit code is unverified].
- **IDT:** interrupt gates only; `set_trap_gate` was removed in 2017 as unused [read]. Handlers turn interrupts back on themselves if the interrupted code had them on (`cond_local_irq_enable`) [read]. DPL 3 only on vectors 3 and 4 [read].
- **Every vector has a gate** once the APIC is up: 0-31 named stubs, the rest an IRQ stub or a spurious one [read]. Early boot: vectors 0-31 to `early_idt_handler_array`, no IST, "can't work before cpu_init() ... sets up TSS" [read].
- **The IDT is read-only:** mapped read-only in the CPU entry area and loaded from there, the original made read-only too, "so that the sidt instruction will not leak the location of the kernel, and to defend the IDT against arbitrary memory write vulnerabilities" [read]. The GDT and TSS are mapped read-only there too, with the writable GDT loaded around `ltr` [read].
- **Stubs:** one `idtentry` macro a vector: `cld`, a fake error code (-1) where the CPU pushes none, then all 15 registers pushed and zeroed (against speculation); the C function gets the frame and the error code [read].
- **`pt_regs`:** r15, r14, r13, r12, rbp, rbx, r11, r10, r9, r8, rax, rcx, rdx, rsi, rdi, orig_ax, then the CPU's five: 168 bytes, leaving the stack 8 off 16; Linux compiles with 8-byte stack alignment for it [read].
- **IST:** #DF, NMI, #DB, #MC (and #VC under SEV) each have an 8 KiB stack (`EXCEPTION_STKSZ`), with a 4 KiB unmapped guard page below each [read]. Kernel stacks are 16 KiB [read].
- **IST's catch:** a second event of the same vector resets RSP to the same top and overwrites the first's frame: "x86-64 'IST' hardware stacks cannot nest without races" [read]. Linux's NMI entry keeps a nesting flag and copies of the frame on its stack for that; #DB disables breakpoints while it runs [read].
- **CR2 first:** `exc_page_fault` and `exc_double_fault` read CR2 before anything else [read].
- **Stack overflow:** the #DF handler checks CR2 against the stack guard pages: "BUG: %s stack guard page was hit at %px (stack is %px..%px)", then panics "%s stack guard hit" [read]. Otherwise "PANIC: double fault, error_code: 0x%lx" [read].

### What a kernel fault prints

```
BUG: unable to handle page fault for address: ffff888000000000
#PF: supervisor write access in kernel mode
#PF: error_code(0x0002) - not-present page
Oops: Oops: 0002 [#1] SMP PTI
RIP: 0010:someFunction+0x12/0x40
Code: <42 bytes before> <<the byte at RIP>> <21 after>
RSP: 0018:ffffc90000003e58 EFLAGS: 00010246
RAX: ... RBX: ... RCX: ...            (five lines, three registers each)
FS:  ...(0000) GS:...(0000) knlGS:...
CS:  0010 DS: 0000 ES: 0000 CR0: 0000000080050033
CR2: ... CR3: ... CR4: ...
```

- **The first line:** "BUG: kernel NULL pointer dereference, address: %px" below one page, "kernel tried to execute NX-protected page - exploit attempt?" for a fetch from a no-execute page, otherwise "BUG: unable to handle page fault for address: %px" [read].
- **The reason:** checked in order not-present, reserved bit, protection key, RMP, else "permissions violation" [read].
- **#GP:** "Oops: general protection fault, probably for non-canonical address 0x...: 0000 [#1]", the hint guessed from the instruction [read].
- **`Code:`** 64 bytes around RIP; "Unable to access opcode bytes at 0x%lx." when they cannot be read [read].
- The oops ends in "Kernel panic - not syncing: Fatal exception" when it panics [unverified: `oops_end` not read].

## The others

| | Kernel CS | Gate for exceptions | #DF | NMI | #MC | #DB | IST stack | Stubs |
|---|---|---|---|---|---|---|---|---|
| Linux | 0x10 | interrupt | IST | IST | IST | IST | 8 KiB + guard | `idtentry` macro, fake -1 |
| FreeBSD | 0x20 | interrupt | IST1 | IST2 | IST3 | IST4 | 4 KiB | `TRAP`, `TRAP_ERR` macros, fake 0 |
| OpenBSD | 0x08 | interrupt | IST1 | IST2 | | | 1 KiB, 2 KiB | one per vector |
| Managarm | 0x20 | interrupt | IST2 | IST3 | | | 60 KiB | one macro, fake 0 |
| Asterinas | 0x08 | interrupt | | | | | none | `.rept 256`, fake 0 |
| Haiku | 0x08 | interrupt | IST1 | | | | 4 KiB | 16-byte-aligned array, fake 0 |

- **All six use interrupt gates and assembly stubs** that build one frame for one C handler [read]. Not GCC's `interrupt` attribute: it keeps no SSE or x87 state and "the system will crash if the wrong kind of handler is used" [read, GCC].
- **All clear the direction flag** before C: `cld`, or FreeBSD's `pushfq` and `popfq` clearing DF and AC [read].
- **A per-core pointer on top of each IST stack** (FreeBSD, OpenBSD, Managarm), since GS cannot be trusted there [read].
- **Managarm** switches GDTs early (a three-entry one, CS reloaded by `lretq`) with an early IDT for #DE, #UD, #DF, #GP, #PF that each panic [read]. It treats any fault with interrupts off as fatal [read].
- **FreeBSD's report:** "Fatal trap 12: page fault while in kernel mode", the CPU, "fault virtual address", "fault code = supervisor read data, page not present", CS:RIP, SS:RSP, RBP, RFLAGS decoded, the registers [read].
- **Asterinas has no IST at all:** a kernel stack overflow there resets the machine [read, by search; inf].

## The plan

What ClowderOS takes, and what its cost grows with.

- **Our GDT, Linux's layout:** the same 16 entries and selectors (kernel code 0x10, user 0x33, 0x2b, 0x23, TSS 0x40), so user programs see Linux's values. Loaded first thing in `kernelMain`, CS reloaded by a far return, before Limine's memory is reclaimed. One GDT and TSS a core, static for the boot core; the other cores' with SMP.
- **The TSS:** the IST pointers; the I/O map's base past its limit, so user port I/O faults (Linux's); RSP0 when user mode comes.
- **One IDT for all cores, every vector a gate:** 0-31 named, 32-255 to an "unexpected vector" handler until the APIC step. Interrupt gates only; DPL 3 on 3 and 4. Read-only once filled, as Linux's; hiding its address waits for KASLR.
- **Stubs:** 256 of them from one `.rept` in an assembly file, 16 bytes apart, each pushing a 0 error code where the CPU does not and its vector, then one common path: `cld`, the 15 registers in `pt_regs`'s order, the C handler.
- **The frame:** 15 registers, vector, error code, the CPU's five: 22 words, 176 bytes, so the stack stays 16-aligned for C without Linux's 8-byte alignment flag [inf]. Its offsets are checked by `static_assert` against the assembly's.
- **IST stacks:** #DF, NMI, #MC and #DB each their own, 8 KiB with a guard page, Linux's; from vmalloc, which already leaves a guard page after each range, so a core's stacks are the same code for every core. Before memory is up the IDT runs without IST, as Linux's early IDT.
- **The handler:** CR2 read first; a kernel-mode exception prints Linux's oops lines (the page fault's three, `RIP:` with the symbol, `Code:` only when RIP is in the kernel's code, the registers, CR0, CR2, CR3, CR4), then panics "Fatal exception", the call stack walked from the faulting frame. A #DF with CR2 in a guard page says the stack guard page was hit.
- **NMI and #MC panic for now,** as nothing sends them yet; real handling comes with the APIC and the watchdog (a roadmap line).
- **Cost:** nothing at idle and nothing per instruction; an exception costs the stub's 17 pushes and pops. Memory: 4 KiB of IDT, 256 stubs (4 KiB), 4 IST stacks of 8 KiB a core.
