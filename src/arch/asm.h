// Assembler macros the entry, switch and copy files share (interrupt_stubs.S, switch_stacks.S, syscall_entry.S,
// user_copy.S); for the assembler only. Each file is assembled into the Windows tests too, which are COFF: ELF's
// directives only under __ELF__. clang-format reads this as C and would break the macros, so it is off.
#pragma once

#include "arch/patch.h"
#include "arch/pcid.h"
#include "arch/safe_return.h"
#include "arch/syscall.h"

#ifdef __ASSEMBLER__
// clang-format off

// The kernel's entry code, in pages of its own (kernel.ld): under page-table isolation the only code a program's table
// maps (mm/entry_area.h).
.macro ENTRY_TEXT
#ifdef __ELF__
    .section .entry.text, "ax", @progbits
#else
    .text
#endif
    // A section of our own naming starts at any byte; the syscall entry, run on every call, is first in its file.
    .balign 16
.endm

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

// A call to the function in r11, as Clang makes the C code's: the boot rewrites it for the CPU (arch/retpoline.h).
.macro CALL_R11
    cs
    call __x86_indirect_thunk_r11
.endm

// A return, as Clang makes the C code's: the boot rewrites it for the CPU (arch/returns.h).
.macro RETURN
    cs
    jmp __x86_return_thunk
.endm

// The registers in the reverse of struct InterruptFrame's order (arch/idt.h), Linux's pt_regs order, and back. rax
// is pushed as given: a register, or a system call's -ENOSYS; rdx too, an NMI from user mode having saved it.
.macro PUSH_REGISTERS rax=%rax rdx=%rdx
    pushq %rdi
    pushq %rsi
    pushq \rdx
    pushq %rcx
    pushq \rax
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
    POP_REGISTERS_BUT_RDI
    popq %rdi
.endm

.macro POP_REGISTERS_BUT_RDI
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
.endm

// The entries are assembled twice, for CPUs without page-table isolation and (entry_isolated.S) with it, so the first
// pay nothing and no branch can be mispredicted past a switch: a global name differs, and these macros are empty
// without it. CR3's bits for the program's table are arch/pcid.h's; every other table the kernel loads has them clear.
// The same instructions run with PCID and without, which only changes the words they read, so QEMU's software CPU,
// which lacks it, tests them all. Linux patches its code for PCID at boot.
#ifdef ENTRY_ISOLATED
#define ENTRY_NAME(name) name##Isolated
#else
#define ENTRY_NAME(name) name
#endif

// Linux's SWITCH_TO_KERNEL_CR3, on an entry from user mode, before anything outside the doorway is touched, the
// kernel's GS loaded. RSP1 holds the bit keeping the TLB, 0 without PCID.
.macro SWITCH_TO_KERNEL_TABLE scratch
#ifdef ENTRY_ISOLATED
    movq %cr3, \scratch
    andq $~(CR3_USER_TABLE | CR3_USER_NUMBER), \scratch
    orq %gs:coreTables+CORE_TABLES_RSP1(%rip), \scratch
    movq \scratch, %cr3
#endif
.endm

// Linux's SWITCH_TO_USER_CR3, on the entry stack: from here to user mode only the doorway is mapped. The table and
// whether its TLB entries are to be flushed, once, are arch/pcid.h's.
.macro SWITCH_TO_USER_TABLE scratch
#ifdef ENTRY_ISOLATED
    movq %gs:pcidCore+PCID_CORE_USER_TABLE(%rip), \scratch
    xorq %gs:pcidCore+PCID_CORE_USER_FLUSH(%rip), \scratch
    movq $0, %gs:pcidCore+PCID_CORE_USER_FLUSH(%rip)
    movq \scratch, %cr3
#endif
.endm

// Linux's SAVE_AND_SWITCH_TO_KERNEL_CR3, for an entry from the kernel that may come while the program's table is
// loaded: CR3 kept in r14, which C keeps, and put back after if it was the program's. Clobbers rax. With PCID both
// writes flush their number, always right and rare: only between an entry or exit's first and last instructions.
.macro SAVE_AND_SWITCH_TABLE
#ifdef ENTRY_ISOLATED
    movq %cr3, %r14
    btq $CR3_USER_TABLE_BIT, %r14
    jnc .Lkernel_table\@
    movq %r14, %rax
    andq $~(CR3_USER_TABLE | CR3_USER_NUMBER), %rax
    movq %rax, %cr3
.Lkernel_table\@:
#endif
.endm

.macro RESTORE_TABLE
#ifdef ENTRY_ISOLATED
    btq $CR3_USER_TABLE_BIT, %r14
    jnc .Lkeep_table\@
    movq %r14, %cr3
.Lkeep_table\@:
#endif
.endm

// Linux's CLEAR_REGS: the user's values out of every register the C code below could use speculatively, once pushed.
// rdi and rax carry the call's arguments next, so they are set, not cleared.
.macro CLEAR_REGISTERS
    xorl %esi, %esi
    xorl %edx, %edx
    xorl %ecx, %ecx
    xorl %r8d, %r8d
    xorl %r9d, %r9d
    xorl %r10d, %r10d
    xorl %r11d, %r11d
    xorl %ebx, %ebx
    xorl %ebp, %ebp
    xorl %r12d, %r12d
    xorl %r13d, %r13d
    xorl %r14d, %r14d
    xorl %r15d, %r15d
.endm

// Linux's ALTERNATIVE "", instruction, feature: a NOP as long as the instruction, which the boot writes over it where
// the feature is wanted (arch/patch.h, whose struct PatchSite the row is). One reaching memory or code by RIP says at
// which byte its displacement starts, and what it must reach; and whether that is the safe return's page, which runs
// elsewhere. The Windows tests keep the NOPs.
.macro PATCH_IN feature, instruction, displacement=0, target, inSafeReturn=0
    PATCH_ROW .Lpatch_place\@, .Lpatch_code\@, \feature, "\instruction", \displacement, "\target", \inSafeReturn
.Lpatch_place\@:
    .nops .Lpatch_code\@_end - .Lpatch_code\@
.endm

// Linux's ALTERNATIVE_2: another instruction as long, for the PATCH_IN at place, so other CPUs run one NOP, not two. At
// most one of a place's features may be wanted.
.macro PATCH_OR place, feature, instruction, displacement=0, target, inSafeReturn=0
    PATCH_ROW \place, .Lpatch_code\@, \feature, "\instruction", \displacement, "\target", \inSafeReturn
.endm

.macro PATCH_ROW place, code, feature, instruction, displacement, target, inSafeReturn
#ifdef __ELF__
    .pushsection .patch_code, "a", @progbits
#else
    .pushsection .patch_code, "dr"
#endif
\code:
    \instruction
\code\()_end:
    .popsection
#ifdef __ELF__
    .pushsection .patch_sites, "a", @progbits
#else
    .pushsection .patch_sites, "dr"
#endif
    .balign 4
    .long \place - .
    .long \code - .
.ifb \target
    .long 0
.else
    .long \target - .
.endif
    .byte \code\()_end - \code
    .byte \feature
    .byte \displacement
    .byte \inSafeReturn
    .popsection
.endm

// Linux's ASM_CLAC on every entry from an interrupt: user code may set AC, which would lift SMAP in the kernel.
.macro CLAC_IF_SMAP
    PATCH_IN PATCH_SMAP, clac
.endm

// Linux's STAC: user pages open to the kernel until the next CLAC, around a user copy alone.
.macro STAC_IF_SMAP
    PATCH_IN PATCH_SMAP, stac
.endm

// Linux's CLEAR_CPU_BUFFERS, last before user mode: with the right microcode VERW empties the buffers inside the core
// that a program could sample (MDS, MMIO Stale Data, TSA). Only its memory form does, and by then every other register
// is the program's, so RIP finds the word. Changes ZF, which the return then loads. An NMI after it, returning to the
// kernel, may leave a little behind: rare and not to be aimed, accepted as in Linux (its mds.rst).
.macro CLEAR_BUFFERS
    PATCH_IN PATCH_VERW, "verw verwSelector(%rip)", 3, verwSelector
.endm

// Linux's CLEAR_BRANCH_HISTORY, at a system call before the first indirect jump or call; leaves rax and rcx 0.
.macro CLEAR_BRANCH_HISTORY
    PATCH_IN PATCH_BRANCH_HISTORY, "call clearBranchHistory", 1, clearBranchHistory
.endm

// IBRS at entry and exit (docs/architecture/speculation.md), on Intel CPUs before enhanced IBRS: a jump patched in to a
// piece of code away from the entries, which jumps back, so other CPUs run a NOP. Jumps, not a call: after the exit's
// write a return could be guessed from what a program trained (Retbleed). Linux has the code inline, jumped over. All
// need the kernel's GS and table, and clobber rax, rcx and rdx. At an entry the same place takes the jump to IBPB's
// piece instead, where that is asked for: IBRS at entry is only ever Intel's, IBPB at entry AMD's.
.macro IBRS_PIECE body, entry=0
.Librs_place\@:
    PATCH_IN PATCH_IBRS, "{disp32} jmp .Librs\@", 1, .Librs\@
.Librs_back\@:
.if \entry
    PATCH_OR .Librs_place\@, PATCH_IBPB, "{disp32} jmp .Libpb\@", 1, .Libpb\@
.endif
#ifdef __ELF__
    .pushsection .text.ibrs, "ax", @progbits
#else
    .pushsection .text$ibrs, "xr"
#endif
.Librs\@:
    movl ibrsRegister(%rip), %ecx
    \body
    jmp .Librs_back\@
.if \entry
.Libpb\@:
    IBPB_BODY
    jmp .Librs_back\@
.endif
    .popsection
.endm

// Linux's write_ibpb: every branch guess made so far dropped (PRED_CMD's IBPB). On some CPUs (Linux's IBPB_NO_RET) the
// return predictor keeps its own, so it is filled; here on every CPU, as the IBPB itself costs far more.
.macro IBPB_BODY command=$PRED_CMD_IBPB
    movl $MSR_PRED_CMD, %ecx
    movl \command, %eax
    xorl %edx, %edx
    wrmsr
    FILL_RETURNS %ecx
.endm

// Linux's FILL_RETURN_BUFFER: the return predictor's entries overwritten by 32 calls, each with a trap where a return
// guessed from it would run. Two a turn, as Google measured fastest; the LFENCE stops the loop's end being guessed
// early.
.macro FILL_RETURNS counter
    movl $16, \counter
.Lfill\@:
    call .Lfill_first\@
    int3
.Lfill_first\@:
    call .Lfill_second\@
    int3
.Lfill_second\@:
    addq $16, %rsp
    decl \counter
    jnz .Lfill\@
    lfence
.endm

// The register written with rdx, whole.
.macro IBRS_WRITE
    movl %edx, %eax
    shrq $32, %rdx
    wrmsr
.endm

// Linux's IBRS_ENTER, on an entry from user mode, before the first indirect branch or return.
.macro IBRS_ENTER
    IBRS_PIECE IBRS_ENTER_BODY, 1
.endm

// Linux's IBRS_EXIT, after the last return before user mode.
.macro IBRS_EXIT
    IBRS_PIECE IBRS_EXIT_BODY
.endm

// Linux's IBRS_ENTER save_reg and IBRS_EXIT save_reg, for an entry from the kernel that may come where IBRS is off
// (an NMI, #DB, #DF or #MC in an entry or exit): the register kept in r15, which C keeps, and put back after.
.macro IBRS_SAVE_AND_ENTER
    IBRS_PIECE IBRS_SAVE_BODY, 1
.endm

.macro IBRS_RESTORE
    IBRS_PIECE IBRS_RESTORE_BODY
.endm

.macro IBRS_ENTER_BODY
    movq %gs:ibrsValue(%rip), %rdx
    IBRS_WRITE
.endm

.macro IBRS_EXIT_BODY
    movq %gs:ibrsValue(%rip), %rdx
    andq $~IBRS_ON, %rdx
    IBRS_WRITE
.endm

.macro IBRS_SAVE_BODY
    rdmsr
    shlq $32, %rdx
    orq %rdx, %rax
    movq %rax, %r15
    testl $IBRS_ON, %eax
    jz .Librs_off\@
    // On already: nothing runs, even as a guess, as if it were not.
    lfence
    jmp .Librs_on\@
.Librs_off\@:
    IBRS_ENTER_BODY
.Librs_on\@:
.endm

.macro IBRS_RESTORE_BODY
    movq %r15, %rdx
    IBRS_WRITE
.endm

// Linux's CALL_UNTRAIN_RET, against SRSO and Retbleed (arch/safe_return.h, arch/zen2_return.h): on an entry that may
// come from user mode, the kernel's table and a stack loaded, before the first return. Zen 3 and 4's must itself be the
// call. Clobbers rax.
.macro UNTRAIN_RETURNS
.Luntrain\@:
    PATCH_IN PATCH_SAFE_RETURN, "call safeReturnPage", 1, safeReturnPage, 1
    PATCH_OR .Luntrain\@, PATCH_SAFE_RETURN_ZEN2, "call zen2Untrain", 1, zen2Untrain
    PATCH_OR .Luntrain\@, PATCH_UNTRAIN, "call retbleedUntrain", 1, retbleedUntrain
.endm

// Linux's FIXUP_INTR_SAFERET, on an entry from the kernel, rip and rsp the interrupted ones in the CPU's frame: between
// the safe return's two instructions the CPU's guess is safe only if nothing runs in between, so a return interrupted
// there is finished here, in the frame. Clobbers rdx; no stack. Found there, the kernel's table is loaded, as only it
// maps either form, so the interrupted stack can be read. The piece lies with the entries, which a program's table maps.
// The C preprocessor leaves quoted text alone, so the instruction below gets the number by a name of the assembler.
.set .Lsafe_return_second_page, SAFE_RETURN_SECOND_PAGE
.macro FIX_SAFE_RETURN rip, rsp
.Lsafe_return_place\@:
    PATCH_IN PATCH_SAFE_RETURN, "{disp32} jmp .Lsafe_return\@", 1, .Lsafe_return\@
    PATCH_OR .Lsafe_return_place\@, PATCH_SAFE_RETURN_ZEN2, "{disp32} jmp .Lsafe_return\@", 1, .Lsafe_return\@
.Lsafe_return_back\@:
#ifdef __ELF__
    .pushsection .entry.text.safe_return, "ax", @progbits
#else
    .pushsection .text$safe_return, "xr"
#endif
.Lsafe_return\@:
    PATCH_IN PATCH_SAFE_RETURN, "leaq safeReturnSequence + .Lsafe_return_second_page(%rip), %rdx", 3, \
        "safeReturnSequence + .Lsafe_return_second_page", 1
    PATCH_OR .Lsafe_return\@, PATCH_SAFE_RETURN_ZEN2, "leaq zen2SafeReturn(%rip), %rdx", 3, zen2SafeReturn
    cmpq %rdx, \rip
    je .Lsafe_return_whole\@
    addq $SAFE_RETURN_RET, %rdx
    cmpq %rdx, \rip
    je .Lsafe_return_ret\@
    jmp .Lsafe_return_back\@
.Lsafe_return_whole\@:
    addq $8, \rsp
.Lsafe_return_ret\@:
    movq \rsp, %rdx
    movq (%rdx), %rdx
    movq %rdx, \rip
    addq $8, \rsp
    jmp .Lsafe_return_back\@
    .popsection
.endm

// Linux's _ASM_EXTABLE_UA: a fault at instruction goes on at fixup (lib/extable.h's entry, offsets from each field).
// The section holds no addresses to fix, so the Windows tests take it as read-only data.
.macro EXCEPTION_TABLE instruction, fixup
#ifdef __ELF__
    .pushsection __ex_table, "a"
#else
    .pushsection __ex_table, "dr"
#endif
    .balign 4
    .long \instruction - .
    .long \fixup - .
    .popsection
.endm

// Linux's macros of these names: an LFENCE on each path after the CS test, so a mispredicted branch never runs with the
// other GS (the swapgs speculation attack, CVE-2019-1125), on the CPUs that need it (speculation/choose.c).
.macro FENCE_SWAPGS_USER_ENTRY
    PATCH_IN PATCH_FENCE_SWAPGS_USER, lfence
.endm

.macro FENCE_SWAPGS_KERNEL_ENTRY
    PATCH_IN PATCH_FENCE_SWAPGS_KERNEL, lfence
.endm

// GS's base saved in rbx and this core's set from the IST stack's top word, slot bytes above RSP (arch/syscall.h's
// entryIstGs); and put back. rdmsr and wrmsr take ECX, EDX:EAX, clobbered.
.macro SAVE_AND_SET_GS_BASE slot
    movl $0xc0000101, %ecx
    rdmsr
    shlq $32, %rdx
    orq %rdx, %rax
    movq %rax, %rbx
    movq \slot(%rsp), %rax
    movq %rax, %rdx
    shrq $32, %rdx
    wrmsr
.endm

.macro RESTORE_GS_BASE
    movl $0xc0000101, %ecx
    movq %rbx, %rax
    movq %rbx, %rdx
    shrq $32, %rdx
    wrmsr
.endm

// clang-format on
#endif
