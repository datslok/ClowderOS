# User mode and the `syscall` entry

How a program's code runs in ring 3 and calls the kernel: address spaces, the `syscall` instruction's entry and its two returns, interrupts from user mode, the vector registers. From Linux and FreeBSD, written Dec 6, 2026, before the code; the plan for the roadmap's user-mode item. The GDT's layout: `docs/research/INTERRUPTS.md`; the switch and FPU notes: `docs/research/SCHEDULER.md`.

## Sources

- Linux (github.com/torvalds/linux, master of Dec 2026): `arch/x86/entry/entry_64.S` (`entry_SYSCALL_64`, `common_interrupt_return`, `error_entry`, `paranoid_entry`), `calling.h`, `syscall_64.c`; `arch/x86/kernel/cpu/common.c` (`syscall_init`); `kernel/entry/common.c`, `include/linux/entry-common.h`, `arch/x86/include/asm/entry-common.h`; `arch/x86/include/asm/fpu/sched.h`, `arch/x86/kernel/fpu/core.c`, `xstate.c`; `arch/x86/mm/init_64.c` (`preallocate_vmalloc_pages`), `pgtable.c` (`pgd_ctor`); `arch/x86/include/asm/page_64_types.h`.
- FreeBSD (main): `sys/amd64/amd64/exception.S` (`fast_syscall`), `trap.c` (`amd64_syscall`). Managarm, Haiku, Asterinas: not read for this.

## The `syscall` instruction

- **What the CPU does:** RIP to RCX, RFLAGS (RF cleared) to R11, then CS and SS from `STAR`, RIP from `LSTAR`, RFLAGS masked by `SYSCALL_MASK`; the stack is not changed [read, Linux's comment].
- **Registers:** RAX the number; arguments in RDI, RSI, RDX, R10, R8, R9 (R10, not RCX, which the CPU takes) [read].
- **`STAR`:** bits 32-47 the kernel's CS (0x10), bits 48-63 the base of the user selectors, Linux's `__USER32_CS` (0x23): `sysret` takes CS as base + 16 (0x33) and SS as base + 8 (0x2b) [read]. That is why the GDT puts user data between the two user codes.
- **`SYSCALL_MASK`:** Linux clears CF, PF, AF, ZF, SF, TF, IF, DF, OF, IOPL, NT, RF, AC, ID: "clear as much as possible to minimize user space-kernel interference" [read]. So entry runs with interrupts off and AC (SMAP's override) clear.
- **`CSTAR`** (32-bit `syscall`) is written only on non-Intel: Intel has no 32-bit `syscall`, and the write raises #VE in a TDX guest [read]. Linux without 32-bit support points it at `entry_SYSCALL32_ignore`, returning -ENOSYS [read].

## Linux's entry

- **In:** `swapgs`; the user RSP saved in a per-core scratch word (`cpu_tss_rw.sp2`); CR3 switched when PTI is on; RSP the thread's stack top (`cpu_current_top_of_stack`) [read].
- **The frame:** SS (`__USER_DS`), the user RSP, R11 (flags), CS (`__USER_CS`), RCX (RIP), then RAX as `orig_ax`, then `PUSH_AND_CLEAR_REGS rax=$-ENOSYS`: every register pushed and zeroed, so speculation finds no user value in them; the saved RAX slot starts at -ENOSYS [read].
- **The call:** `do_syscall_64(regs, nr)` with the number sign-extended from 32 bits, "as syscall numbers are treated as int"; interrupts still off, turned on in C [read]. FreeBSD turns them on (`sti`) in the assembly once the frame is half built [read].
- **The number:** `nr < NR_syscalls`, then `array_index_nospec` so a mispredicted check reads no table slot past the end; a `switch` with `sys_ni_syscall` (-ENOSYS) for holes [read]. An unknown number sets -ENOSYS, except -1, which keeps RAX as it was: "a historical bogosity", left for tracers [read]. The x32 range (bit 30) is the next try, compiled out without x32.
- **Unknown calls** are not logged by Linux [read].

## The two ways back

- **`sysret`** only when every check passes (`do_syscall_64` returns true), else `iret` [read]:
  - RCX == RIP and R11 == RFLAGS (`sysret` restores from those);
  - CS and SS the defaults in `STAR`;
  - RIP below `TASK_SIZE_MAX`: "On Intel CPUs, SYSRET with non-canonical RCX/RIP will #GP in kernel space. This essentially lets the user take over the kernel, since userspace controls RSP" [read]. FreeBSD checks the same (`PCB_FULL_IRET`) [read]; its CVE-2012-0217 was this bug [mem].
  - neither RF nor TF set: `sysret` cannot restore RF, and TF would trap at once [read].
- **`TASK_SIZE_MAX`** is (1 << 47) - 4096 with 4-level paging (`DEFAULT_MAP_WINDOW`): the last user page left unmapped below the canonical hole [read].
- **The `sysret` exit:** registers popped, RSP onto the per-core trampoline stack, CR3 to the user's, `swapgs`, `CLEAR_CPU_BUFFERS` (VERW, MDS), `sysretq` [read].
- **The `iret` exit** (`swapgs_restore_regs_and_return_to_usermode`): registers popped, `orig_ax` dropped, `swapgs`, `CLEAR_CPU_BUFFERS`, a check that the frame says user mode (else `ud2`), `iretq` [read].
- **Before either,** `syscall_exit_to_user_mode` runs the work loop with interrupts on: reschedule, signals, notify-resume; then interrupts off and the flags read again, until none is left [read]. Then the arch part: the vector registers loaded if `TIF_NEED_FPU_LOAD` [read].

## Interrupts and exceptions from user mode

- **Ordinary entries** (`error_entry`): registers pushed and cleared; if the saved CS has its low bits set, `swapgs`, then `FENCE_SWAPGS_USER_ENTRY` (an LFENCE where the CPU needs it), so a mispredicted branch cannot run with the user's GS; the kernel path has `FENCE_SWAPGS_KERNEL_ENTRY` for the opposite case [read].
- **NMI, #MC, #DB, #DF** (`paranoid_entry`) can arrive between any two instructions, even between `syscall`'s landing and its `swapgs`, so the saved CS cannot say which GS is loaded [read]. With FSGSBASE: the GS base read and kept, the core's kernel base written, the kept value written back on exit; the unconditional write needs no LFENCE [read]. Without FSGSBASE: the GS base MSR's sign tells (the kernel's is negative, user space cannot set one without FSGSBASE) [read].
- **From user mode** these four use the thread's stack as an ordinary entry would; only from kernel mode do they stay on their IST stacks [read].

## Address spaces

- **The kernel half is shared:** a new process's top-level table copies the kernel's 256 upper entries (`pgd_ctor`, `clone_pgd_range`) [read].
- **So those entries must never change:** Linux allocates every second-level table under the vmalloc area at boot, "or they will be missing in process page-tables later", panicking if it cannot [read]. The direct map is built whole at boot.
- **Kernel threads** have no address space of their own and keep the last one loaded (`active_mm`, lazy TLB), so switching to one costs no CR3 write [read, SCHEDULER.md].

## The vector registers

- **Linux:** the kernel uses none; switching away from a user thread saves them eagerly, the next thread's are loaded only on its return to user (`TIF_NEED_FPU_LOAD`), skipped when the core still holds them (`last_cpu` and the owner match) [read].
- **A new thread's state:** FCW 0x37f, MXCSR 0x1f80 (`MXCSR_DEFAULT`), the rest in its init state [read].
- **XSAVES** (compacted, supervisor states) is used where the CPU has it, XSAVEC or XSAVE otherwise; user states only in XCR0 [read].

## The plan

- **Address spaces:** a process's top-level table with the kernel half copied; every top-level entry of the kernel half made at boot, as Linux's preallocation, so copies never go stale; CR3 written only when it changes; kernel threads borrow the loaded one and hold a reference to it.
- **The entry:** Linux's MSRs, mask and `STAR`; its frame order; registers cleared; a table by Linux's numbers (`syscall_64.tbl`) with the nospec clamp; -ENOSYS and the -1 quirk; Linux's `sysret` checks, else `iret`. The kernel stack's top written to the TSS's RSP0 at each switch, as FreeBSD, until KPTI brings Linux's trampoline stack. Calls first: `exit` (60), `sched_yield` (24).
- **Unknown calls logged,** unlike Linux: rate-limited, with Linux's name, so a program's first missing call shows. The table holds every name of `syscall_64.tbl`.
- **The exit loop:** reschedule and, later, signals, with interrupts on; then the vector registers.
- **From user mode:** `swapgs` and LFENCE; a fault in user code ends the thread with Linux's signal and line, the default of an unhandled one, until signals (phase 5).
- **NMI, #MC, #DB, #DF from the kernel** save GS's base, set the core's and put it back, as Linux's `paranoid_entry` with FSGSBASE, but by MSR: FSGSBASE for user code comes with `arch_prctl`, and these entries are rare. The core's base is read from the IST stack's top word, as FreeBSD keeps its pcpu atop its NMI stack, where Linux needs RDPID (missing on the test laptop's Kaby Lake) or a GDT limit and an array.
- **Vector registers:** an XSAVE area for each user thread sized from CPUID, every user state the CPU has in XCR0 that Linux enables by default (x87, SSE, AVX, AVX-512; not MPX, dropped; not PKRU, which waits for protection keys' calls); saved at a switch away, restored on return to user, skipped when still held; FXSAVE where there is no XSAVE, as QEMU's default CPU. AMX's permission request (`arch_prctl`) waits for a CPU with AMX. QEMU's software CPU has XSAVEOPT but neither XSAVEC nor XSAVES, so the compacted format is tried only on real machines.
- **Cost:** a call is about 15 pushes and pops, one table jump and `sysret`; XSAVE only when a core leaves a user thread; idle costs nothing.
- **Later, on the roadmap:** KPTI on CPUs with Meltdown (the test laptop's Kaby Lake); speculation defences chosen per CPU as Linux's defaults (Spectre v2, the RSB at a switch, MDS's VERW, SRSO on Zen 4).
