// The 256 interrupt entry stubs and their common path (docs/research/INTERRUPTS.md), and the NMI's own entry
// (docs/research/NMI_MCE.md). Each stub pushes a 0 where the CPU pushes no error code, then its vector, so every vector
// leaves one frame (struct InterruptFrame, arch/idt.h) for one C function. Assembled into the Windows tests too, which
// read the stubs' bytes: no ELF-only directives. From user mode both entries swap GS and leave by the syscall entry's
// iret (arch/syscall.h, docs/architecture/syscalls.md). Assembled again for page-table isolation (entry_isolated.S,
// docs/architecture/pti.md).
#include "arch/asm.h"
#include "arch/idt.h"

// RFLAGS' direction flag, and its bit 1, always set.
#define RFLAGS_DIRECTION 0x400
#define RFLAGS_FIXED 0x2
// struct InterruptFrame's size and the offsets of its vector, RIP, CS and RSP.
#define FRAME_SIZE 176
#define FRAME_VECTOR 120
#define FRAME_RIP 136
#define FRAME_CS 144
#define FRAME_RSP 160
// The IST stack's GS word, seen from RSP once the frame is pushed: the frame's end is where the TSS started the stack.
#define FRAME_GS_SLOT (FRAME_SIZE + IST_TOP_RESERVE - IST_GS_BASE_SLOT)

    ENTRY_TEXT
    .globl ENTRY_NAME(interruptStubs)
    .balign INTERRUPT_STUB_SIZE
ENTRY_NAME(interruptStubs):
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

// The registers pushed and cleared (Linux's PUSH_AND_CLEAR_REGS), the frame handed to interruptDispatch; then popped,
// the vector and error code dropped, and iretq back to where the interrupt came in. The direction flag is cleared
// first, as the C ABI expects and every kernel read does (Linux, the BSDs, Managarm, Haiku, Asterinas); AC too, the
// user's to set.
interruptCommon:
    cld
    PUSH_REGISTERS
    testb $3, FRAME_CS(%rsp)
    jz .LfromKernel
    // From user mode, Linux's error_entry: the kernel's GS and table, and the frame on the thread's stack. An IST
    // vector (#DB, #MC) comes in elsewhere, with isolation every vector does; it is copied there, Linux's sync_regs,
    // so its handler runs as any user entry's.
    swapgs
    FENCE_SWAPGS_USER_ENTRY
    SWITCH_TO_KERNEL_TABLE %rax
    CLAC_IF_SMAP
    CLEAR_REGISTERS
    IBRS_ENTER
    UNTRAIN_RETURNS
    movq %gs:syscallStackTop(%rip), %rdi
    subq $FRAME_SIZE, %rdi
    cmpq %rdi, %rsp
    je .LonThreadStack
    movq %rsp, %rsi
    movl $FRAME_SIZE / 8, %ecx
    rep movsq
    leaq -FRAME_SIZE(%rdi), %rsp
.LonThreadStack:
    call syscallEnterFromUser
    movq %rsp, %rdi
    call interruptDispatch
    // The work before user mode, then out by the syscall entry's iret, which swaps GS back.
    movq %rsp, %rdi
    call syscallExitToUser
    movq %rsp, %rdi
    jmp ENTRY_NAME(entryReturnToUser)
.LfromKernel:
    FENCE_SWAPGS_KERNEL_ENTRY
    FIX_SAFE_RETURN FRAME_RIP(%rsp), FRAME_RSP(%rsp)
    CLEAR_REGISTERS
    // #DB, #DF and #MC, on their IST stacks, may come where the user's GS or table is loaded (between swapgs and
    // sysret): Linux's paranoid_entry, both saved, the kernel's set, put back after.
    movq FRAME_VECTOR(%rsp), %rax
    cmpq $1, %rax
    je .Lparanoid
    cmpq $8, %rax
    je .Lparanoid
    cmpq $18, %rax
    je .Lparanoid
.LplainKernel:
    CLAC_IF_SMAP
    movq %rsp, %rdi
    call interruptDispatch
    jmp .LkernelExit
.Lparanoid:
    // With isolation the gates come here only once the stacks hold their GS words.
#ifndef ENTRY_ISOLATED
    cmpb $0, entryIstGs(%rip)
    je .LplainKernel
#endif
    SAVE_AND_SWITCH_TABLE
    CLAC_IF_SMAP
    SAVE_AND_SET_GS_BASE FRAME_GS_SLOT
    IBRS_SAVE_AND_ENTER
    UNTRAIN_RETURNS
    movq %rsp, %rdi
    call interruptDispatch
    IBRS_RESTORE
    RESTORE_GS_BASE
    RESTORE_TABLE
.LkernelExit:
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
// rest of struct InterruptFrame. The stack comes zeroed, so the flag starts clear. From user mode none of this: the
// frame goes to the thread's stack, as Linux's (nmiFromUser).
    .globl ENTRY_NAME(nmiEntry)
ENTRY_NAME(nmiEntry):
    cld
    testb $3, 8(%rsp)
    jnz nmiFromUser
    pushq %rdx
    // Before the frame is looked at or copied, so every copy has it; a nested NMI's too, which returns by its own.
    FIX_SAFE_RETURN 8(%rsp), 32(%rsp)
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
    CLEAR_REGISTERS
    // Paranoid as interruptCommon's IST vectors, always: the stack held its GS word before the gate came here. From T,
    // the outermost frame's 136 bytes and the frame's 136 more.
    SAVE_AND_SWITCH_TABLE
    CLAC_IF_SMAP
    SAVE_AND_SET_GS_BASE (272 + IST_TOP_RESERVE - IST_GS_BASE_SLOT)
    IBRS_SAVE_AND_ENTER
    UNTRAIN_RETURNS
    movq %rsp, %rdi
    call nmiDispatch
    IBRS_RESTORE
    RESTORE_GS_BASE
    RESTORE_TABLE
    POP_REGISTERS
    // Past the vector, the error code and the outermost frame, to the iret frame; the direction flag set as the
    // marker, then the flag cleared.
    addq $56, %rsp
    std
    movq $0, 40(%rsp)
    iretq
#ifdef __ELF__
    .type ENTRY_NAME(nmiEntry), @function
    .size ENTRY_NAME(nmiEntry), . - ENTRY_NAME(nmiEntry)
#endif

// An NMI from user mode, Linux's asm_exc_nmi's user path: the kernel's GS and table, the CPU's frame copied to the
// thread's stack, the frame built there, nmiDispatch, then out by the syscall entry's iret, which ends the NMI's
// blocking. No work before user mode, as Linux's: an NMI handler never asks for any. The kernel's stack is empty while
// user code runs, so nothing of it is overwritten; a nested NMI comes from the kernel and takes the path above.
nmiFromUser:
    swapgs
    FENCE_SWAPGS_USER_ENTRY
    pushq %rdx
    SWITCH_TO_KERNEL_TABLE %rdx
    CLAC_IF_SMAP
    movq %rsp, %rdx
    movq %gs:syscallStackTop(%rip), %rsp
    // SS, RSP, RFLAGS, CS, RIP, above the RDX just pushed.
    pushq 40(%rdx)
    pushq 32(%rdx)
    pushq 24(%rdx)
    pushq 16(%rdx)
    pushq 8(%rdx)
    pushq $0
    pushq $2
    PUSH_REGISTERS rdx=(%rdx)
    CLEAR_REGISTERS
    IBRS_ENTER
    UNTRAIN_RETURNS
    movq %rsp, %rdi
    call nmiDispatch
    movq %rsp, %rdi
    jmp ENTRY_NAME(entryReturnToUser)
#ifdef __ELF__
    .type nmiFromUser, @function
    .size nmiFromUser, . - nmiFromUser
#endif
