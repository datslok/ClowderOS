// The 256 interrupt entry stubs and their common path (docs/research/INTERRUPTS.md). Each stub pushes a 0 where the
// CPU pushes no error code, then its vector, so every vector leaves one frame (struct InterruptFrame, arch/idt.h)
// for one C function. Assembled into the Windows tests too, which read the stubs' bytes: no ELF-only directives.
// From user mode (phase 4) the common path adds swapgs and clears the registers against speculation, as Linux's.
#include "arch/idt.h"

    .text
    .globl interruptStubs
    .balign INTERRUPT_STUB_SIZE
interruptStubs:
    .set vector, 0
    .rept IDT_VECTORS
    .balign INTERRUPT_STUB_SIZE, 0xcc
    .if vector >= 32 || ((EXCEPTION_ERROR_CODES >> vector) & 1) == 0
    pushq $0
    .endif
    pushq $vector
    jmp interruptCommon
    .set vector, vector + 1
    .endr

// The registers pushed in the reverse of struct InterruptFrame's order, the frame handed to interruptDispatch; then
// popped, the vector and error code dropped, and iretq back to where the interrupt came in. The direction flag is
// cleared first, as the C ABI expects and every kernel read does (Linux, the BSDs, Managarm, Haiku, Asterinas).
interruptCommon:
    cld
    pushq %rdi
    pushq %rsi
    pushq %rdx
    pushq %rcx
    pushq %rax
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
    movq %rsp, %rdi
    call interruptDispatch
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
    addq $16, %rsp
    iretq
// Named with its size in the kernel's symbols, so a call stack through it says so; ELF only, as the tests are COFF.
#ifdef __ELF__
    .type interruptCommon, @function
    .size interruptCommon, . - interruptCommon
#endif
