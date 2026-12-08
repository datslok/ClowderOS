// The boot's user programs (init/user_tests.h; its own name, as a .c and a .S of one name make one object):
// position-independent code the test copies onto a user page, so only
// its bytes matter here; read-only data in the kernel. Each ends by exit(2), its status 0 when every check passed,
// else the number of the check that failed. Linux's x86-64 calls: number in rax, arguments rdi, rsi, rdx, r10, r8,
// r9; rcx and r11 lost.
#include "arch/asm.h"

#define SYS_SCHED_YIELD 24
#define SYS_EXIT 60
#define SYS_ARCH_PRCTL 158
#define ARCH_SET_GS 0x1001
#define ARCH_SET_FS 0x1002
#define ARCH_GET_FS 0x1003
#define ARCH_GET_GS 0x1004
#define USER_DS 0x2b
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
// preemption from user mode lets anything else run on its core. Its first act is a 1 in the data page (USER_DATA), so
// the kernel knows it is in user mode. With an address in RDI (a kernel one, where the CPU
// has FSGSBASE), GS's base is that address meanwhile, through the interrupts and NMIs. With a value in ESI, TSC_AUX must
// read as it all the while (test-ibrs). Then exit(0), or exit(1) when the base changed, exit(2) when TSC_AUX differed.
userProgramSpin:
    movl $1, 0x600000
    testq %rdi, %rdi
    jz 1f
    wrgsbase %rdi
1:
    testl %esi, %esi
    jz 4f
    rdtscp
    cmpl %esi, %ecx
    je 4f
    movl $2, %edi
    jmp 3f
4:
    movq userProgramSpinFlag(%rip), %rax
    testq %rax, %rax
    jz 1b
    testq %rdi, %rdi
    jz 2f
    rdgsbase %rax
    cmpq %rax, %rdi
    movl $1, %edi
    jne 3f
2:
    xorl %edi, %edi
3:
    movl $SYS_EXIT, %eax
    syscall
    ud2
    .balign 8
userProgramSpinFlag:
    .quad 0
userProgramSpinEnd:

// Makes one system call after another until its flag is set, as the spinner's, then exit(0); exit(1) when one was not
// 0 or lost a register or the stack, exit(2) when TSC_AUX was not ESI, if not 0, after one.
    .globl userProgramCalls
    .globl userProgramCallsFlag
    .globl userProgramCallsEnd
userProgramCalls:
    movq %rsp, %rbx
    movl $0x7777, %edi
1:
    movl $SYS_SCHED_YIELD, %eax
    syscall
    testq %rax, %rax
    jnz 2f
    cmpq %rsp, %rbx
    jne 2f
    cmpq $0x7777, %rdi
    jne 2f
    testl %esi, %esi
    jz 4f
    rdtscp
    cmpl %esi, %ecx
    je 4f
    movl $2, %edi
    jmp 3f
4:
    cmpq $0, userProgramCallsFlag(%rip)
    je 1b
    xorl %edi, %edi
    jmp 3f
2:
    movl $1, %edi
3:
    movl $SYS_EXIT, %eax
    syscall
    ud2
    .balign 8
userProgramCallsFlag:
    .quad 0
userProgramCallsEnd:

// Beside another thread on its core: with RDI 1 it asks by prctl for guarded branches and no store bypass, waits by
// yields until its flag is set, as the spinner's, then yields 1000 times, TSC_AUX after each what it wished: ESI, with
// STIBP's and SSBD's bits (6) if it asked. Last it takes the wishes back, and reads ESI alone. exit(0), or the number of
// the check that failed.
#define SYS_PRCTL 157
.macro SPECULATION_CONTROL option, which, control
    movl $SYS_PRCTL, %eax
    movl $\option, %edi
    movl $\which, %esi
    movl $\control, %edx
    xorl %r10d, %r10d
    xorl %r8d, %r8d
    syscall
.endm
    .globl userProgramWishes
    .globl userProgramWishesFlag
    .globl userProgramWishesEnd
userProgramWishes:
    movl %esi, %ebp
    movl %esi, %r12d
    movl %edi, %r13d
    testl %r13d, %r13d
    jz 1f
    // Set: PR_SPEC_STORE_BYPASS (0) and PR_SPEC_INDIRECT_BRANCH (1) to PR_SPEC_DISABLE; get: that and PR_SPEC_PRCTL.
    SPECULATION_CONTROL 53, 0, 4
    movl $1, %ebx
    testq %rax, %rax
    jnz 9f
    SPECULATION_CONTROL 53, 1, 4
    movl $2, %ebx
    testq %rax, %rax
    jnz 9f
    SPECULATION_CONTROL 52, 1, 0
    movl $3, %ebx
    cmpq $5, %rax
    jne 9f
    orl $6, %r12d
1:
    movl $SYS_SCHED_YIELD, %eax
    syscall
    cmpq $0, userProgramWishesFlag(%rip)
    je 1b
    movl $1000, %r14d
2:
    movl $4, %ebx
    rdtscp
    cmpl %r12d, %ecx
    jne 9f
    movl $SYS_SCHED_YIELD, %eax
    syscall
    decl %r14d
    jnz 2b
    testl %r13d, %r13d
    jz 3f
    SPECULATION_CONTROL 53, 0, 2
    SPECULATION_CONTROL 53, 1, 2
3:
    movl $5, %ebx
    rdtscp
    cmpl %ebp, %ecx
    jne 9f
    xorl %ebx, %ebx
9:
    movl %ebx, %edi
    movl $SYS_EXIT, %eax
    syscall
    ud2
    .balign 8
userProgramWishesFlag:
    .quad 0
userProgramWishesEnd:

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

// Two threads of one space on one core taking ROUNDS turns each, the turn passed by a word in the shared data page
// (USER_TURN): RBP is this thread's turn, 0 or 1, R14 its round from 1. Between turns a thread waits by sched_yield, so
// every turn follows a switch to the other and back. A program is WAIT_TURN, its checks (jumping to 8f on a changed
// value), then END_TURNS: exit 0, else the round (low 8 bits, made odd so never 0) of the first value found changed.
#define ROUNDS 1000
#define USER_TURN 0x600000
#define TURN_STOP 2

// The other's failure ends the wait, with 0xff.
.macro WAIT_TURN
.Lwait\@:
    cmpq %rbp, USER_TURN
    je .Lmine\@
    movl $0xff, %edi
    cmpq $TURN_STOP, USER_TURN
    je 9f
    movl $SYS_SCHED_YIELD, %eax
    syscall
    jmp .Lwait\@
.Lmine\@:
.endm

.macro END_TURNS again
    // The other's turn: 1 - RBP.
    movl $1, %eax
    subq %rbp, %rax
    movq %rax, USER_TURN
    incl %r14d
    cmpl $ROUNDS, %r14d
    jbe \again
    xorl %edi, %edi
    jmp 9f
8:
    // A changed value: the turn set to STOP, so the other thread ends too and both exit codes tell.
    movl %r14d, %edi
    orl $1, %edi
    movq $TURN_STOP, USER_TURN
9:
    movl $SYS_EXIT, %eax
    syscall
.endm

// Keeps its own values in every vector register over the turns: XMMn's halves both RDI + n, YMMn's upper half the same
// where the CPU has AVX (R15 1), MXCSR RSI; RDX its turn.
    .globl userProgramFpuKeep
    .globl userProgramFpuKeepEnd
userProgramFpuKeep:
    // AVX in use: CPUID 1 ECX's AVX (28) and OSXSAVE (27) bits, then XCR0's SSE and AVX states, as user code is told to
    // check: the CPU still says AVX where the kernel turned it off.
    movq %rdi, %r12
    movq %rsi, %r13
    movq %rdx, %rbp
    movl $1, %eax
    cpuid
    xorl %r15d, %r15d
    andl $0x18000000, %ecx
    cmpl $0x18000000, %ecx
    jne 2f
    xorl %ecx, %ecx
    xgetbv
    andl $6, %eax
    cmpl $6, %eax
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
    WAIT_TURN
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
    END_TURNS 4b
userProgramFpuKeepEnd:

// Keeps its own segment registers over the turns: FS's base RDI, GS's RSI, RDX its turn. Turn 0 sets the bases by
// arch_prctl, which leaves FS and GS 0, and has the user's data selector in DS and ES; turn 1 has it in FS and GS, which
// zeroes their bases, then writes them itself where they are not to be 0 (only with FSGSBASE), and leaves DS and ES 0.
// EBX holds what DS and ES must be, R15D FS and GS. The bases are read back by arch_prctl, which every CPU can.
    .globl userProgramSegmentsKeep
    .globl userProgramSegmentsKeepEnd
userProgramSegmentsKeep:
    movq %rdi, %r12
    movq %rsi, %r13
    movq %rdx, %rbp
    movl $1, %r14d
    subq $16, %rsp
    testq %rbp, %rbp
    jnz 1f
    movl $SYS_ARCH_PRCTL, %eax
    movl $ARCH_SET_FS, %edi
    movq %r12, %rsi
    syscall
    testq %rax, %rax
    jnz 8f
    movl $SYS_ARCH_PRCTL, %eax
    movl $ARCH_SET_GS, %edi
    movq %r13, %rsi
    syscall
    testq %rax, %rax
    jnz 8f
    movl $USER_DS, %ebx
    xorl %r15d, %r15d
    movl %ebx, %ds
    movl %ebx, %es
    jmp 2f
1:
    xorl %ebx, %ebx
    movl $USER_DS, %r15d
    movl %r15d, %fs
    movl %r15d, %gs
    movq %r12, %rax
    orq %r13, %rax
    jz 2f
    wrfsbase %r12
    wrgsbase %r13
2:
    WAIT_TURN
    .irp segment, ds, es
    movl %\segment, %eax
    cmpl %ebx, %eax
    jne 8f
    .endr
    .irp segment, fs, gs
    movl %\segment, %eax
    cmpl %r15d, %eax
    jne 8f
    .endr
    movl $SYS_ARCH_PRCTL, %eax
    movl $ARCH_GET_FS, %edi
    movq %rsp, %rsi
    syscall
    cmpq %r12, (%rsp)
    jne 8f
    movl $SYS_ARCH_PRCTL, %eax
    movl $ARCH_GET_GS, %edi
    movq %rsp, %rsi
    syscall
    cmpq %r13, (%rsp)
    jne 8f
    END_TURNS 2b
userProgramSegmentsKeepEnd:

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
