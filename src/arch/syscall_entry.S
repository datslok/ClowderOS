// The syscall instruction's entries and the ways back to user mode (arch/syscall.h), Linux's entry_SYSCALL_64 in our
// own words. Per-core words are read %gs:name(%rip), as Linux's PER_CPU_VAR: GS's base is the core's copy's distance
// from the template, so the template's address, taken relative to RIP in this position-independent kernel, lands on
// the copy. Assembled into the Windows tests too, never run there.
#include "arch/asm.h"
#include "arch/syscall.h"

    ENTRY_TEXT

// The CPU has put RIP in RCX and RFLAGS in R11, masked the flags (interrupts off) and left the user's stack. GS first,
// then the stack; the frame as an interrupt's, the number where the error code goes, the call's result starting at
// -ENOSYS (Linux's PUSH_AND_CLEAR_REGS rax=$-ENOSYS). The stack's top is 16-aligned and the frame 176 bytes, so the
// call is made aligned.
FUNCTION syscallEntry
    swapgs
    movq %rsp, %gs:syscallUserStack(%rip)
    movq %gs:syscallStackTop(%rip), %rsp
    pushq $SYSCALL_USER_DATA
    pushq %gs:syscallUserStack(%rip)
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
    xorl %eax, %eax
    call syscallDispatch
    testb %al, %al
    jz syscallExitIret
    // sysret, the checks passed: RCX and R11 come back as RIP and RFLAGS. The user's stack last, then GS.
    POP_REGISTERS
    addq $16, %rsp
    movq 24(%rsp), %rsp
    swapgs
    sysretq
END syscallEntry

// syscallReturnToUser(frame rdi): the iret exit, the frame on the thread's stack as an entry left it, the kernel's
// GS loaded. Linux's swapgs_restore_regs_and_return_to_usermode, its check that the frame returns to user mode (ring
// 3 in CS's low bits) kept: a kernel frame returning here would run with the user's GS.
FUNCTION syscallReturnToUser
    movq %rdi, %rsp
syscallExitIret:
    POP_REGISTERS
    addq $16, %rsp
    testb $3, 8(%rsp)
    jz 1f
    swapgs
    iretq
1:
    ud2
END syscallReturnToUser

// A 32-bit program's syscall, on CPUs that have it, until 32-bit programs run: -ENOSYS straight back, as Linux's
// entry_SYSCALL32_ignore. Nothing was swapped or saved.
FUNCTION syscallEntry32
    movl $-SYSCALL_ENOSYS, %eax
    sysretl
END syscallEntry32
