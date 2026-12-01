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

    /* The kernel's code, named for the panic's call stack: a return address outside it is not the kernel's. */
    .text : {
        kernelCodeStart = .;
        *(.text .text.*)
        kernelCodeEnd = .;
    } :text

    . = ALIGN(CONSTANT(MAXPAGESIZE));

    /* Each kind's bounds, page-aligned, so the kernel's own page tables give each its protection (mm/kernel_image.h). */
    .rodata : {
        kernelRodataStart = .;
        *(.rodata .rodata.*)
    } :rodata

    . = ALIGN(CONSTANT(MAXPAGESIZE));

    kernelRodataEnd = .;

    /* First the data read-only once the kernel has started (RO_AFTER_INIT, arch/sections.h), pages of its own; then
       Limine's requests, kept though nothing refers to them (Limine reads them), its markers around them. */
    .data : {
        kernelDataStart = .;
        *(.data..ro_after_init)
        . = ALIGN(CONSTANT(MAXPAGESIZE));
        kernelRoAfterInitEnd = .;
        KEEP(*(.limine_requests_start))
        KEEP(*(.limine_requests))
        KEEP(*(.limine_requests_end))
        *(.data .data.*)
    } :data

    .bss : {
        kernelBssStart = .;
        *(.bss .bss.*)
        *(COMMON)
        kernelBssEnd = .;
        . = ALIGN(CONSTANT(MAXPAGESIZE));
        kernelDataEnd = .;
    } :data

    /DISCARD/ : {
        *(.eh_frame*)
        *(.note .note.*)
    }
}
