// A Linux program's first instruction, for the boot tests' programs (tests/programs/): the registers as the kernel
// left them, before C touches any, folded into one word, then the program's check, then exit_group with its result,
// as glibc's _exit ends a program.
// x86-64's psABI: RSP points at argc, 16-aligned; RDX holds a function for atexit, 0 when there is none.

    .text
    .globl _start
    .type _start, @function
_start:
    // The flags first, before an instruction below changes them.
    pushfq
    mov %rax, %rsi
    or %rbx, %rsi
    or %rcx, %rsi
    or %rdx, %rsi
    or %rdi, %rsi
    or %rbp, %rsi
    or %r8, %rsi
    or %r9, %rsi
    or %r10, %rsi
    or %r11, %rsi
    or %r12, %rsi
    or %r13, %rsi
    or %r14, %rsi
    or %r15, %rsi
    pop %rdx
    mov %rsp, %rdi
    // Back to RSP as it came, 16-aligned if the kernel's is, so the call keeps the psABI's alignment.
    call programCheck
    mov %eax, %edi
    mov $231, %eax
    syscall
    ud2
    .size _start, . - _start

    .section .note.GNU-stack, "", @progbits
