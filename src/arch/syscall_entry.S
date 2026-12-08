// The syscall instruction's entries and the ways back to user mode (arch/syscall.h), Linux's entry_SYSCALL_64 in our
// own words. Per-core words are read %gs:name(%rip), as Linux's PER_CPU_VAR: GS's base is the core's copy's distance
// from the template, so the template's address, taken relative to RIP in this position-independent kernel, lands on
// the copy. Assembled into the Windows tests too, never run there; and again for page-table isolation
// (entry_isolated.S).
#include "arch/asm.h"
#include "arch/syscall.h"

// Where the entry keeps the user's stack pointer. With isolation, before the switch: the TSS's unused RSP2, as Linux's,
// in the one page of the core's data the program's table maps. Without, beside syscallStackTop in one cache line.
#ifdef ENTRY_ISOLATED
#define USER_STACK coreTables+CORE_TABLES_RSP2(%rip)
#else
#define USER_STACK syscallUserStack(%rip)
#endif
// The entry stack's top, with isolation RSP0.
#define ENTRY_STACK coreTables+CORE_TABLES_RSP0(%rip)
// The frame once all but RDI is popped: RDI, the vector, the error code, then the CPU's words.
#define LEFT_RIP 24
#define LEFT_CS 32
#define LEFT_FLAGS 40
#define LEFT_RSP 48
#define LEFT_SS 56

    ENTRY_TEXT

// The CPU has put RIP in RCX and RFLAGS in R11, masked the flags (interrupts off) and left the user's stack. GS first,
// then the stack; the frame as an interrupt's, the number where the error code goes, the call's result starting at
// -ENOSYS (Linux's PUSH_AND_CLEAR_REGS rax=$-ENOSYS). The stack's top is 16-aligned and the frame 176 bytes, so the
// call is made aligned.
FUNCTION ENTRY_NAME(syscallEntry)
    swapgs
    movq %rsp, %gs:USER_STACK
    SWITCH_TO_KERNEL_TABLE %rsp
    movq %gs:syscallStackTop(%rip), %rsp
    pushq $SYSCALL_USER_DATA
    pushq %gs:USER_STACK
    pushq %r11
    pushq $SYSCALL_USER_CODE
    pushq %rcx
    pushq %rax
    // SYSCALL_FRAME_VECTOR, all ones: a 32-bit immediate, sign-extended.
    pushq $-1
    PUSH_REGISTERS rax=$-SYSCALL_ENOSYS
    CLEAR_REGISTERS
    movq %rsp, %rdi
    // Linux reads the number as an int: its upper half is ignored, sign-extended.
    movslq %eax, %rsi
    IBRS_ENTER
    UNTRAIN_RETURNS
    xorl %eax, %eax
    CLEAR_BRANCH_HISTORY
    call syscallDispatch
    testb %al, %al
    jz syscallExitIret
    // sysret, the checks passed: RCX and R11 come back as RIP and RFLAGS. The user's stack last, then GS. With
    // isolation what is still to be loaded goes to the entry stack first, as the thread's is gone after the switch.
    IBRS_EXIT
    POP_REGISTERS_BUT_RDI
#ifdef ENTRY_ISOLATED
    movq %rsp, %rdi
    movq %gs:ENTRY_STACK, %rsp
    pushq LEFT_RSP(%rdi)
    pushq (%rdi)
    SWITCH_TO_USER_TABLE %rdi
    // From here to sysretq's end, for the boot test that an NMI may come here.
    .globl syscallExitSwitched
    .globl syscallExitSwitchedEnd
syscallExitSwitched:
    popq %rdi
    popq %rsp
#else
    popq %rdi
    movq LEFT_RSP-8(%rsp), %rsp
#endif
    swapgs
    CLEAR_BUFFERS
    sysretq
#ifdef ENTRY_ISOLATED
syscallExitSwitchedEnd:
#endif
END ENTRY_NAME(syscallEntry)

// entryReturnToUser(frame rdi): the iret exit, the frame on the thread's stack as an entry left it, the kernel's
// GS loaded. Linux's swapgs_restore_regs_and_return_to_usermode, its check that the frame returns to user mode (ring
// 3 in CS's low bits) kept: a kernel frame returning here would run with the user's GS.
FUNCTION ENTRY_NAME(entryReturnToUser)
    movq %rdi, %rsp
syscallExitIret:
    IBRS_EXIT
    POP_REGISTERS_BUT_RDI
    testb $3, LEFT_CS(%rsp)
    jz 1f
#ifdef ENTRY_ISOLATED
    movq %rsp, %rdi
    movq %gs:ENTRY_STACK, %rsp
    pushq LEFT_SS(%rdi)
    pushq LEFT_RSP(%rdi)
    pushq LEFT_FLAGS(%rdi)
    pushq LEFT_CS(%rdi)
    pushq LEFT_RIP(%rdi)
    pushq (%rdi)
    SWITCH_TO_USER_TABLE %rdi
    popq %rdi
#else
    popq %rdi
    addq $16, %rsp
#endif
    swapgs
    CLEAR_BUFFERS
    iretq
1:
    ud2
END ENTRY_NAME(entryReturnToUser)

#ifndef ENTRY_ISOLATED
// A 32-bit program's syscall, on CPUs that have it, until 32-bit programs run: -ENOSYS straight back, as Linux's
// entry_SYSCALL32_ignore. Nothing was swapped or saved.
FUNCTION syscallEntry32
    movl $-SYSCALL_ENOSYS, %eax
    CLEAR_BUFFERS
    sysretl
END syscallEntry32

// VERW's operand, Linux's x86_verw_sel: among the entries' code, as with isolation only that is mapped when VERW runs,
// in a cache line of its own. A writable data segment is the fastest kind.
    .balign 64, 0xcc
    .globl verwSelector
verwSelector:
    .word SYSCALL_KERNEL_DATA
    .balign 64, 0xcc
#endif
