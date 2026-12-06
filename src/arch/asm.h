// Assembler macros the entry and switch files share (interrupt_stubs.S, switch_stacks.S, syscall_entry.S); for the
// assembler only. Each file is assembled into the Windows tests too, which are COFF: ELF's directives only under
// __ELF__. clang-format reads this as C and would break the macros, so it is off.
#pragma once

#ifdef __ASSEMBLER__
// clang-format off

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
// is pushed as given: a register, or a system call's -ENOSYS.
.macro PUSH_REGISTERS rax=%rax
    pushq %rdi
    pushq %rsi
    pushq %rdx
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
    popq %rdi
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

// clang-format on
#endif
