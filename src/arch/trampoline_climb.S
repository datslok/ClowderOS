// The climb a woken core runs from the code page, as Linux's trampoline_64.S (docs/research/TRAMPOLINE.md): real mode,
// 32-bit protected mode, then 64-bit mode on the trampoline's table, where it finds its own stack by its APIC ID and
// calls the kernel. Position-independent: real mode reads the data page through CS, the rest through the code page's
// address computed from CS, so the kernel only copies these bytes. Assembled into the Windows tests too, which read
// its size and labels: no ELF-only directives.
#include "arch/trampoline.h"

#define MSR_PAT 0x277
#define MSR_EFER 0xc0000080
#define CPUID_X2APIC_LEAF 0xb

    .text
    .globl trampolineCode
    .globl trampolineProtected
    .globl trampolineLong
    .globl trampolineCodeEnd

    .code16
trampolineCode:
    // A STARTUP IPI starts the core at CS = page << 8, IP = 0, caches off (CR0.CD and NW, cleared below as Linux's
    // CR0 write does); Linux's wbinvd first.
    cli
    wbinvd
    movw %cs, %ax
    movw %ax, %ds
    // EBX: the code page's address, for the modes that follow.
    xorl %ebx, %ebx
    movw %ax, %bx
    shll $4, %ebx
    lidtl TRAMPOLINE_DATA_OFFSET + TRAMPOLINE_IDTR
    lgdtl TRAMPOLINE_DATA_OFFSET + TRAMPOLINE_GDTR
    movl $TRAMPOLINE_CR0_NO_PAGING, %eax
    movl %eax, %cr0
    ljmpl *(TRAMPOLINE_DATA_OFFSET + TRAMPOLINE_JUMP32)

    .code32
trampolineProtected:
    movl $TRAMPOLINE_DATA32, %eax
    movl %eax, %ds
    movl %eax, %es
    movl %eax, %ss
    movl %eax, %fs
    movl %eax, %gs
    // The kernel's entries use Linux's PAT layout, no-execute and the boot core's CR4 bits (PAE among them).
    movl $MSR_PAT, %ecx
    movl TRAMPOLINE_DATA_OFFSET + TRAMPOLINE_PAT(%ebx), %eax
    movl TRAMPOLINE_DATA_OFFSET + TRAMPOLINE_PAT + 4(%ebx), %edx
    wrmsr
    movl TRAMPOLINE_DATA_OFFSET + TRAMPOLINE_CR4(%ebx), %eax
    movl %eax, %cr4
    movl TRAMPOLINE_DATA_OFFSET + TRAMPOLINE_CR3(%ebx), %eax
    movl %eax, %cr3
    movl $MSR_EFER, %ecx
    movl TRAMPOLINE_DATA_OFFSET + TRAMPOLINE_EFER(%ebx), %eax
    movl TRAMPOLINE_DATA_OFFSET + TRAMPOLINE_EFER + 4(%ebx), %edx
    wrmsr
    // Paging on with EFER.LME: long mode, still running this 32-bit code through the table's 1:1 map.
    movl $TRAMPOLINE_CR0, %eax
    movl %eax, %cr0
    ljmpl *TRAMPOLINE_DATA_OFFSET + TRAMPOLINE_JUMP64(%ebx)

    .code64
trampolineLong:
    // R12: the data page, kept across CPUID, which writes EBX. The 32-bit write clears the register's top half.
    movl %ebx, %r12d
    addq $TRAMPOLINE_DATA_OFFSET, %r12
    movl TRAMPOLINE_CPUID_LEAF(%r12), %eax
    xorl %ecx, %ecx
    cpuid
    cmpl $CPUID_X2APIC_LEAF, TRAMPOLINE_CPUID_LEAF(%r12)
    je 1f
    movl %ebx, %edx
    shrl $24, %edx
1:
    // EDX: this core's APIC ID; searched for in the kernel's list.
    movq TRAMPOLINE_CORES(%r12), %rsi
    movl TRAMPOLINE_CORE_COUNT(%r12), %ecx
2:
    testl %ecx, %ecx
    jz 4f
    cmpl %edx, TRAMPOLINE_CORE_APIC_ID(%rsi)
    je 3f
    addq $TRAMPOLINE_CORE_SIZE, %rsi
    decl %ecx
    jmp 2b
3:
    // Its own stack, in the kernel's half; the frame walk ends at a zero RBP.
    movq TRAMPOLINE_CORE_STACK_TOP(%rsi), %rsp
    movq TRAMPOLINE_CORE_ARGUMENT(%rsi), %rdi
    xorl %ebp, %ebp
    call *TRAMPOLINE_ENTRY(%r12)
    ud2
4:
    // Not on the list: halted for good, as Linux's, until another INIT.
    cli
    hlt
    jmp 4b
trampolineCodeEnd:
