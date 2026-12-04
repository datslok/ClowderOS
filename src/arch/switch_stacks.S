// The switch between kernel stacks and a new thread's first code, as Linux's __switch_to_asm and ret_from_fork_asm
// (arch/switch.h). Assembled into the Windows tests too, which run it: ELF's directives only under __ELF__.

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

    .text

// archSwitchStacks(save rdi, stack rsi, from rdx): the pushes in the reverse of struct SwitchFrame's order.
FUNCTION archSwitchStacks
    pushq %rbp
    pushq %rbx
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    movq %rsp, (%rdi)
    movq %rsi, %rsp
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbx
    popq %rbp
    movq %rdx, %rax
    ret
END archSwitchStacks

// A new thread's first code, reached by archSwitchStacks's ret: start(from, argument), from in rax. The frame pointer
// popped is 0, so the call trace ends here. Start never returns; ud2 traps if it does.
FUNCTION archThreadStart
    movq %rax, %rdi
    movq %r12, %rsi
    callq *%rbx
    ud2
END archThreadStart
