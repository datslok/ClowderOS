// getcpu(unsigned *core, unsigned *node, unused), Linux's __vdso_getcpu: the running core's number, from the limit of
// a segment in its own GDT (arch/gdt.h's GDT_CORE_NUMBER), or, where the CPU has RDPID, from TSC_AUX. Either pointer may
// be null. The node is 0, as the kernel knows one.
    .text
    .balign 16
    .globl __vdso_getcpu
    .type __vdso_getcpu, @function
    .weak getcpu
    .type getcpu, @function
    .globl vdsoReadCore
    .hidden vdsoReadCore
__vdso_getcpu:
getcpu:
    .cfi_startproc
    // SELECTOR_CORE_NUMBER.
    movl $0x7b, %eax
// The image's entry point (vdso.ld), where the kernel finds it: lsl %eax, %eax behind an empty REX prefix, so as long as
// the RDPID the kernel writes over it at boot (proc/kernel_vdso.c).
vdsoReadCore:
    .byte 0x40, 0x0f, 0x03, 0xc0
    testq %rdi, %rdi
    jz 1f
    movl %eax, (%rdi)
1:
    testq %rsi, %rsi
    jz 2f
    movl $0, (%rsi)
2:
    xorl %eax, %eax
    ret
    .cfi_endproc
    .size __vdso_getcpu, . - __vdso_getcpu
    .size getcpu, . - getcpu
