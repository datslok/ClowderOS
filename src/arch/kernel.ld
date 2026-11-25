/* Where the kernel's pieces go in memory. The top 2 GB of the address space, as Limine's template and
   -mcmodel=kernel expect; one program header per kind of permission, so pages get the right protection. */
OUTPUT_FORMAT(elf64-x86-64)
ENTRY(kernelMain)

PHDRS {
    text   PT_LOAD;
    rodata PT_LOAD;
    data   PT_LOAD;
}

SECTIONS {
    /* The Makefile's KERNEL_VIRTUAL_BASE, its one home (--defsym). */
    . = KERNEL_VIRTUAL_BASE;

    .text : {
        *(.text .text.*)
    } :text

    . = ALIGN(CONSTANT(MAXPAGESIZE));

    .rodata : {
        *(.rodata .rodata.*)
    } :rodata

    . = ALIGN(CONSTANT(MAXPAGESIZE));

    /* Limine's requests, kept though nothing refers to them (Limine reads them), its markers around them. */
    .data : {
        KEEP(*(.limine_requests_start))
        KEEP(*(.limine_requests))
        KEEP(*(.limine_requests_end))
        *(.data .data.*)
    } :data

    .bss : {
        *(.bss .bss.*)
        *(COMMON)
    } :data

    /DISCARD/ : {
        *(.eh_frame*)
        *(.note .note.*)
    }
}
