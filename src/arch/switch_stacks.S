// The switch between kernel stacks and a new thread's first code, as Linux's __switch_to_asm and ret_from_fork_asm
// (arch/switch.h). Assembled into the Windows tests too, which run it: ELF's directives only under __ELF__.
#include "arch/asm.h"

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
    // Linux's FILL_RETURN_BUFFER: the return predictor's entries, left by the thread before and maybe its program, are
    // overwritten by 32 calls, each with a trap where a return guessed from it would run. Two a turn, as Google
    // measured fastest; the LFENCE stops the loop's end being guessed early. Where not needed the boot writes a jump
    // over it, as a flag's test could itself be guessed wrong ({disp32}: of a length known at once, for its NOP). r12
    // is popped below.
    PATCH_IN PATCH_SKIP_RETURN_FILL, "{disp32} jmp switchReturnsFilled", 1, switchReturnsFilled
    movl $16, %r12d
1:
    call 2f
    int3
2:
    call 3f
    int3
3:
    addq $16, %rsp
    decl %r12d
    jnz 1b
    lfence
    .globl switchReturnsFilled
switchReturnsFilled:
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbx
    popq %rbp
    movq %rdx, %rax
    RETURN
END archSwitchStacks

// A new thread's first code, reached by archSwitchStacks's ret: start(from, argument), from in rax. The frame pointer
// popped is 0, so the call trace ends here. Start never returns; ud2 traps if it does.
FUNCTION archThreadStart
    movq %rax, %rdi
    movq %r12, %rsi
    movq %rbx, %r11
    CALL_R11
    ud2
END archThreadStart
