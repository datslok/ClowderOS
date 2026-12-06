// The boot's user programs (init/user_tests.h; its own name, as a .c and a .S of one name make one object):
// position-independent code the test copies onto a user page, so only
// its bytes matter here; read-only data in the kernel. Each ends by exit(2), its status 0 when every check passed,
// else the number of the check that failed. Linux's x86-64 calls: number in rax, arguments rdi, rsi, rdx, r10, r8,
// r9; rcx and r11 lost.
#include "arch/asm.h"

#define SYS_SCHED_YIELD 24
#define SYS_EXIT 60
#define ENOSYS 38

    .section .rodata
    .globl userProgramSyscalls
    .globl userProgramSyscallsEnd

// Unknown calls, -1, and the registers a call keeps.
userProgramSyscalls:
    // 1: a number Linux has no call for is -ENOSYS.
    movl $9999, %eax
    syscall
    movl $1, %edi
    cmpq $-ENOSYS, %rax
    jne 9f
    // 2: -1 leaves rax as the entry set it, -ENOSYS.
    movq $-1, %rax
    syscall
    movl $2, %edi
    cmpq $-ENOSYS, %rax
    jne 9f
    // 3: sched_yield is 0, and every register but rax, rcx and r11 comes back as it went in, the stack too.
    movq $0x1111, %rbx
    movq $0x2222, %rbp
    movq $0x3333, %r12
    movq $0x4444, %r13
    movq $0x5555, %r14
    movq $0x6666, %r15
    movq $0x7777, %rdi
    movq $0x8888, %rsi
    movq $0x9999, %rdx
    movq $0xaaaa, %r8
    movq $0xbbbb, %r9
    movq $0xcccc, %r10
    // The stack checked by a word left on it: read back from anywhere else, it would differ.
    pushq $0x5a5a
    movl $SYS_SCHED_YIELD, %eax
    syscall
1:
    // 4: the return address in rcx, the instruction after syscall, as sysret and iret both leave it.
    leaq 1b(%rip), %r11
    cmpq %r11, %rcx
    movl $4, %r11d
    jne 8f
    movl $3, %r11d
    testq %rax, %rax
    jne 8f
    cmpq $0x1111, %rbx
    jne 8f
    cmpq $0x2222, %rbp
    jne 8f
    cmpq $0x3333, %r12
    jne 8f
    cmpq $0x4444, %r13
    jne 8f
    cmpq $0x5555, %r14
    jne 8f
    cmpq $0x6666, %r15
    jne 8f
    cmpq $0x7777, %rdi
    jne 8f
    cmpq $0x8888, %rsi
    jne 8f
    cmpq $0x9999, %rdx
    jne 8f
    cmpq $0xaaaa, %r8
    jne 8f
    cmpq $0xbbbb, %r9
    jne 8f
    cmpq $0xcccc, %r10
    jne 8f
    popq %rax
    cmpq $0x5a5a, %rax
    jne 8f
    xorl %edi, %edi
    jmp 9f
8:
    movl %r11d, %edi
9:
    movl $SYS_EXIT, %eax
    syscall
    ud2
userProgramSyscallsEnd:

    .globl userProgramSpin
    .globl userProgramSpinFlag
    .globl userProgramSpinEnd
// Spins, never calling the kernel, until its flag (written by the kernel through the direct map) is set: only a
// preemption from user mode lets anything else run on its core. Then exit(0).
userProgramSpin:
1:
    movq userProgramSpinFlag(%rip), %rax
    testq %rax, %rax
    jz 1b
    movl $SYS_EXIT, %eax
    xorl %edi, %edi
    syscall
    ud2
    .balign 8
userProgramSpinFlag:
    .quad 0
userProgramSpinEnd:

// A new thread's vector state is Linux's init state: FCW 0x37f, MXCSR 0x1f80. exit(1) or exit(2) on a wrong one.
    .globl userProgramFpuDefaults
    .globl userProgramFpuDefaultsEnd
userProgramFpuDefaults:
    subq $16, %rsp
    fnstcw (%rsp)
    movzwl (%rsp), %eax
    movl $1, %edi
    cmpl $0x37f, %eax
    jne 1f
    stmxcsr (%rsp)
    movl (%rsp), %eax
    movl $2, %edi
    cmpl $0x1f80, %eax
    jne 1f
    xorl %edi, %edi
1:
    movl $SYS_EXIT, %eax
    syscall
userProgramFpuDefaultsEnd:

// Keeps its own values in every vector register over 1000 turns with another thread of its space on its core, the
// turn passed by a word in the shared data page (USER_TURN): XMMn's halves both RDI + n, YMMn's upper half the same
// where the CPU has AVX (R15 1), MXCSR RSI; RDX its turn's number, 0 or 1. Between turns it waits by sched_yield, so
// every turn follows a switch to the other and back. Exit 0, else the turn number (low 8 bits, made odd so never 0)
// of the first value found changed.
#define ROUNDS 1000
#define USER_TURN 0x600000
#define TURN_STOP 2
    .globl userProgramFpuKeep
    .globl userProgramFpuKeepEnd
userProgramFpuKeep:
    // AVX in use: CPUID 1 ECX's AVX (28) and OSXSAVE (27) bits, as user code is told to check.
    movq %rdi, %r12
    movq %rsi, %r13
    movq %rdx, %rbp
    movl $1, %eax
    cpuid
    xorl %r15d, %r15d
    andl $0x18000000, %ecx
    cmpl $0x18000000, %ecx
    jne 2f
    movl $1, %r15d
2:
    subq $64, %rsp
    movl %r13d, (%rsp)
    ldmxcsr (%rsp)
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
    leaq \n(%r12), %rax
    movq %rax, %xmm\n
    punpcklqdq %xmm\n, %xmm\n
    testl %r15d, %r15d
    jz 3f
    vinsertf128 $1, %xmm\n, %ymm\n, %ymm\n
3:
    .endr
    movl $1, %r14d
4:
    // Wait for this thread's turn, yielding; the other's failure ends the wait.
    cmpq %rbp, USER_TURN
    je 7f
    movl $0xff, %edi
    cmpq $TURN_STOP, USER_TURN
    je 9f
    movl $SYS_SCHED_YIELD, %eax
    syscall
    jmp 4b
7:
    stmxcsr (%rsp)
    cmpl %r13d, (%rsp)
    jne 8f
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
    leaq \n(%r12), %rax
    testl %r15d, %r15d
    jz 5f
    vmovdqu %ymm\n, (%rsp)
    cmpq %rax, 16(%rsp)
    jne 8f
    cmpq %rax, 24(%rsp)
    jne 8f
    jmp 6f
5:
    movdqu %xmm\n, (%rsp)
6:
    cmpq %rax, (%rsp)
    jne 8f
    cmpq %rax, 8(%rsp)
    jne 8f
    .endr
    // The other's turn: 1 - RDX.
    movl $1, %eax
    subq %rbp, %rax
    movq %rax, USER_TURN
    incl %r14d
    cmpl $ROUNDS, %r14d
    jbe 4b
    xorl %edi, %edi
    jmp 9f
8:
    // A changed value: the turn set to STOP, so the other thread ends too (with 0xff) and both exit codes tell.
    movl %r14d, %edi
    orl $1, %edi
    movq $TURN_STOP, USER_TURN
9:
    movl $SYS_EXIT, %eax
    syscall
userProgramFpuKeepEnd:

// Faulting programs, each at the page's start with every register zero; reaching exit(0) means no fault came.
.macro FAULT_PROGRAM name
    .globl \name
    .globl \name\()End
\name:
.endm

.macro FAULT_PROGRAM_END name
    movl $SYS_EXIT, %eax
    xorl %edi, %edi
    syscall
\name\()End:
.endm

// #UD: SIGILL.
FAULT_PROGRAM userProgramInvalid
    ud2
FAULT_PROGRAM_END userProgramInvalid

// cli with IOPL 0: #GP, SIGSEGV.
FAULT_PROGRAM userProgramPrivileged
    cli
FAULT_PROGRAM_END userProgramPrivileged

// A read of the kernel's data at the address the test leaves in RDI, a supervisor page mapped: #PF with error 5
// (present, user), SIGSEGV.
FAULT_PROGRAM userProgramKernelRead
    movq (%rdi), %rax
FAULT_PROGRAM_END userProgramKernelRead

// int3: #BP, a trap, RIP past it; SIGTRAP.
FAULT_PROGRAM userProgramBreak
    int3
FAULT_PROGRAM_END userProgramBreak

// int1 (ICEBP, 0xf1): #DB whatever the gate's privilege, on its IST stack, the frame moved to the thread's; a trap,
// SIGTRAP.
FAULT_PROGRAM userProgramDebug
    .byte 0xf1
FAULT_PROGRAM_END userProgramDebug

// 0 / 0, ECX and EAX zero as every register starts: #DE, SIGFPE.
FAULT_PROGRAM userProgramDivide
    divl %ecx
FAULT_PROGRAM_END userProgramDivide
