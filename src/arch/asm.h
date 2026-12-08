// Assembler macros the entry, switch and copy files share (interrupt_stubs.S, switch_stacks.S, syscall_entry.S,
// user_copy.S); for the assembler only. Each file is assembled into the Windows tests too, which are COFF: ELF's
// directives only under __ELF__. clang-format reads this as C and would break the macros, so it is off.
#pragma once

#include "arch/pcid.h"
#include "arch/syscall.h"

#ifdef __ASSEMBLER__
// clang-format off

// The kernel's entry code, in pages of its own (kernel.ld): under page-table isolation the only code a program's table
// maps (mm/entry_area.h).
.macro ENTRY_TEXT
#ifdef __ELF__
    .section .entry.text, "ax", @progbits
#else
    .text
#endif
    // A section of our own naming starts at any byte; the syscall entry, run on every call, is first in its file.
    .balign 16
.endm

// A function's symbol: typed and sized in the kernel's ELF, so a call trace names it.
.macro FUNCTION name
    .globl \name
#ifdef __ELF__
    .type \name, @function
#endif
\name:
.endm

.macro END name
#ifdef __ELF__
    .size \name, . - \name
#endif
.endm

// The registers in the reverse of struct InterruptFrame's order (arch/idt.h), Linux's pt_regs order, and back. rax
// is pushed as given: a register, or a system call's -ENOSYS; rdx too, an NMI from user mode having saved it.
.macro PUSH_REGISTERS rax=%rax rdx=%rdx
    pushq %rdi
    pushq %rsi
    pushq \rdx
    pushq %rcx
    pushq \rax
    pushq %r8
    pushq %r9
    pushq %r10
    pushq %r11
    pushq %rbx
    pushq %rbp
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
.endm

.macro POP_REGISTERS
    POP_REGISTERS_BUT_RDI
    popq %rdi
.endm

.macro POP_REGISTERS_BUT_RDI
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbp
    popq %rbx
    popq %r11
    popq %r10
    popq %r9
    popq %r8
    popq %rax
    popq %rcx
    popq %rdx
    popq %rsi
.endm

// The entries are assembled twice, for CPUs without page-table isolation and (entry_isolated.S) with it, so the first
// pay nothing and no branch can be mispredicted past a switch: a global name differs, and these macros are empty
// without it. CR3's bits for the program's table are arch/pcid.h's; every other table the kernel loads has them clear.
// The same instructions run with PCID and without, which only changes the words they read, so QEMU's software CPU,
// which lacks it, tests them all. Linux patches its code for PCID at boot.
#ifdef ENTRY_ISOLATED
#define ENTRY_NAME(name) name##Isolated
#else
#define ENTRY_NAME(name) name
#endif

// Linux's SWITCH_TO_KERNEL_CR3, on an entry from user mode, before anything outside the doorway is touched, the
// kernel's GS loaded. RSP1 holds the bit keeping the TLB, 0 without PCID.
.macro SWITCH_TO_KERNEL_TABLE scratch
#ifdef ENTRY_ISOLATED
    movq %cr3, \scratch
    andq $~(CR3_USER_TABLE | CR3_USER_NUMBER), \scratch
    orq %gs:coreTables+CORE_TABLES_RSP1(%rip), \scratch
    movq \scratch, %cr3
#endif
.endm

// Linux's SWITCH_TO_USER_CR3, on the entry stack: from here to user mode only the doorway is mapped. The table and
// whether its TLB entries are to be flushed, once, are arch/pcid.h's.
.macro SWITCH_TO_USER_TABLE scratch
#ifdef ENTRY_ISOLATED
    movq %gs:pcidCore+PCID_CORE_USER_TABLE(%rip), \scratch
    xorq %gs:pcidCore+PCID_CORE_USER_FLUSH(%rip), \scratch
    movq $0, %gs:pcidCore+PCID_CORE_USER_FLUSH(%rip)
    movq \scratch, %cr3
#endif
.endm

// Linux's SAVE_AND_SWITCH_TO_KERNEL_CR3, for an entry from the kernel that may come while the program's table is
// loaded: CR3 kept in r14, which C keeps, and put back after if it was the program's. Clobbers rax. With PCID both
// writes flush their number, always right and rare: only between an entry or exit's first and last instructions.
.macro SAVE_AND_SWITCH_TABLE
#ifdef ENTRY_ISOLATED
    movq %cr3, %r14
    btq $CR3_USER_TABLE_BIT, %r14
    jnc .Lkernel_table\@
    movq %r14, %rax
    andq $~(CR3_USER_TABLE | CR3_USER_NUMBER), %rax
    movq %rax, %cr3
.Lkernel_table\@:
#endif
.endm

.macro RESTORE_TABLE
#ifdef ENTRY_ISOLATED
    btq $CR3_USER_TABLE_BIT, %r14
    jnc .Lkeep_table\@
    movq %r14, %cr3
.Lkeep_table\@:
#endif
.endm

// Linux's CLEAR_REGS: the user's values out of every register the C code below could use speculatively, once pushed.
// rdi and rax carry the call's arguments next, so they are set, not cleared.
.macro CLEAR_REGISTERS
    xorl %esi, %esi
    xorl %edx, %edx
    xorl %ecx, %ecx
    xorl %r8d, %r8d
    xorl %r9d, %r9d
    xorl %r10d, %r10d
    xorl %r11d, %r11d
    xorl %ebx, %ebx
    xorl %ebp, %ebp
    xorl %r12d, %r12d
    xorl %r13d, %r13d
    xorl %r14d, %r14d
    xorl %r15d, %r15d
.endm

// Linux's ASM_CLAC on an interrupt's entry, where SMAP is on (arch/syscall.h's entryClac): AC is the user's then.
.macro CLAC_IF_SMAP
    cmpb $0, entryClac(%rip)
    je .Lno_clac\@
    clac
.Lno_clac\@:
.endm

// Linux's STAC where SMAP is on: user pages open to the kernel until the next CLAC, around a user copy alone.
.macro STAC_IF_SMAP
    cmpb $0, entryClac(%rip)
    je .Lno_stac\@
    stac
.Lno_stac\@:
.endm

// Linux's _ASM_EXTABLE_UA: a fault at instruction goes on at fixup (lib/extable.h's entry, offsets from each field).
// The section holds no addresses to fix, so the Windows tests take it as read-only data.
.macro EXCEPTION_TABLE instruction, fixup
#ifdef __ELF__
    .pushsection __ex_table, "a"
#else
    .pushsection __ex_table, "dr"
#endif
    .balign 4
    .long \instruction - .
    .long \fixup - .
    .popsection
.endm

// Linux's FENCE_SWAPGS_USER_ENTRY and FENCE_SWAPGS_KERNEL_ENTRY: an LFENCE on both paths after the CS test, so a
// mispredicted branch never runs with the other GS (the swapgs speculation attack, CVE-2019-1125). On every CPU,
// where Linux patches it in only on those affected; choosing per CPU comes with the speculation defences' roadmap line.
.macro FENCE_SWAPGS
    lfence
.endm

// GS's base saved in rbx and this core's set from the IST stack's top word, slot bytes above RSP (arch/syscall.h's
// entryIstGs); and put back. rdmsr and wrmsr take ECX, EDX:EAX, clobbered.
.macro SAVE_AND_SET_GS_BASE slot
    movl $0xc0000101, %ecx
    rdmsr
    shlq $32, %rdx
    orq %rdx, %rax
    movq %rax, %rbx
    movq \slot(%rsp), %rax
    movq %rax, %rdx
    shrq $32, %rdx
    wrmsr
.endm

.macro RESTORE_GS_BASE
    movl $0xc0000101, %ecx
    movq %rbx, %rax
    movq %rbx, %rdx
    shrq $32, %rdx
    wrmsr
.endm

// clang-format on
#endif
