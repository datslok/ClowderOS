// The vDSO as the Makefile built it (src/vdso/), in the kernel's read-only data on pages of its own: programs map these
// very pages.
    .section .rodata.vdso, "a", @progbits
    .balign 4096
    .globl vdsoImageStart
vdsoImageStart:
    .incbin "vdso.so"
    .balign 4096
    .globl vdsoImageEnd
vdsoImageEnd:
