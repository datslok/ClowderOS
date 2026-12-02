// The 256 interrupt entry stubs and their common path (docs/research/INTERRUPTS.md), and the NMI's own entry
// (docs/research/NMI_MCE.md). Each stub pushes a 0 where the CPU pushes no error code, then its vector, so every vector
// leaves one frame (struct InterruptFrame, arch/idt.h) for one C function. Assembled into the Windows tests too, which
// read the stubs' bytes: no ELF-only directives. From user mode (phase 4) the common path adds swapgs and clears the
// registers against speculation, as Linux's.
#include "arch/idt.h"

// RFLAGS' direction flag, and its bit 1, always set.
#define RFLAGS_DIRECTION 0x400
#define RFLAGS_FIXED 0x2

// The registers in the reverse of struct InterruptFrame's order, and back.
.macro PUSH_REGISTERS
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

// The registers pushed, the frame handed to interruptDispatch; then popped, the vector and error code dropped, and
// iretq back to where the interrupt came in. The direction flag is cleared first, as the C ABI expects and every
// kernel read does (Linux, the BSDs, Managarm, Haiku, Asterinas).
interruptCommon:
    cld
    PUSH_REGISTERS
    movq %rsp, %rdi
    call interruptDispatch
    POP_REGISTERS
    addq $16, %rsp
    iretq
// Named with its size in the kernel's symbols, so a call stack through it says so; ELF only, as the tests are COFF.
#ifdef __ELF__
    .type interruptCommon, @function
    .size interruptCommon, . - interruptCommon
#endif

// Linux's nested-NMI entry (its asm_exc_nmi), in our own words. An IRET inside the handler (a fault's, or one on
// purpose) lets the next NMI in while this one runs, and the CPU writes that NMI's frame at the same top of the same
// IST stack. So below the CPU's frame this keeps a flag, "an NMI is running", and two copies of the frame: the
// outermost one, copied once and never changed, the interrupted code's as C sees it; and the iret frame, which the
// exit returns through. A nested NMI runs nothing: it points the iret frame at nmiRepeat and returns, so the running
// NMI goes round once more when it exits. From the stack's top T: the CPU's frame T-40..T, RDX T-48, the flag T-56,
// the iret frame T-96..T-56, the outermost frame T-136..T-96, then the error code, the vector and the registers, the
// rest of struct InterruptFrame. The stack comes zeroed, so the flag starts clear. Kernel mode only: from user mode
// (phase 4) the frame goes to the thread's stack first, as Linux's.
    .globl nmiEntry
nmiEntry:
    cld
    pushq %rdx
    // Came between nmiRepeat and nmiRepeatEnd: the running NMI is copying its frame, about to run again anyway.
    leaq nmiRepeat(%rip), %rdx
    cmpq %rdx, 8(%rsp)
    jb .LnmiNotRepeating
    leaq nmiRepeatEnd(%rip), %rdx
    cmpq %rdx, 8(%rsp)
    jb .LnmiNestedOut
.LnmiNotRepeating:
    cmpq $1, -8(%rsp)
    je .LnmiNested
    // The flag cleared but the exit's IRET not yet run: the interrupted RSP is on this stack, with the direction flag
    // set, which only the exit sets here.
    leaq 48(%rsp), %rdx
    cmpq %rdx, 32(%rsp)
    ja .LnmiFirst
    subq $EXCEPTION_STACK_SIZE, %rdx
    cmpq %rdx, 32(%rsp)
    jb .LnmiFirst
    testl $RFLAGS_DIRECTION, 24(%rsp)
    jz .LnmiFirst
.LnmiNested:
    // The iret frame now returns to nmiRepeat on the outermost frame, interrupts off; CS and SS this NMI's own, the
    // kernel's. Written by moves: a push here would land on the flag.
    leaq nmiRepeat(%rip), %rdx
    movq %rdx, -48(%rsp)
    movq 16(%rsp), %rdx
    movq %rdx, -40(%rsp)
    movq $RFLAGS_FIXED, -32(%rsp)
    leaq -88(%rsp), %rdx
    movq %rdx, -24(%rsp)
    movq 40(%rsp), %rdx
    movq %rdx, -16(%rsp)
.LnmiNestedOut:
    popq %rdx
    iretq
.LnmiFirst:
    movq (%rsp), %rdx
    // The flag, clear; room for the iret frame; the CPU's frame copied to the outermost, SS first. A push reading
    // from RSP reads before it moves.
    pushq $0
    subq $40, %rsp
    .rept 5
    pushq 88(%rsp)
    .endr
nmiRepeat:
    // RSP is T-136, the outermost frame. The flag set, then the outermost frame copied to the iret frame, SS first.
    movq $1, 80(%rsp)
    addq $80, %rsp
    .rept 5
    pushq -48(%rsp)
    .endr
    subq $40, %rsp
nmiRepeatEnd:
    // A nested NMI from here on rewrites the iret frame, never the outermost one this frame ends in.
    pushq $0
    pushq $2
    PUSH_REGISTERS
    movq %rsp, %rdi
    call nmiDispatch
    POP_REGISTERS
    // Past the vector, the error code and the outermost frame, to the iret frame; the direction flag set as the
    // marker, then the flag cleared.
    addq $56, %rsp
    std
    movq $0, 40(%rsp)
    iretq
#ifdef __ELF__
    .type nmiEntry, @function
    .size nmiEntry, . - nmiEntry
#endif
