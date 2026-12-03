/* Where the kernel's pieces go in memory. The top 2 GB of the address space, as Limine's template and
   -mcmodel=kernel expect; one program header per kind of permission, so pages get the right protection. */
OUTPUT_FORMAT(elf64-x86-64)
ENTRY(kernelMain)

/* Permissions stated, not taken from the sections: the per-core template is writable data to the compiler, yet lies
   in the read-only segment. 5 read and execute, 4 read, 6 read and write. */
PHDRS {
    text   PT_LOAD FLAGS(5);
    rodata PT_LOAD FLAGS(4);
    data   PT_LOAD FLAGS(6);
}

SECTIONS {
    /* The Makefile's KERNEL_VIRTUAL_BASE, its one home (--defsym). */
    . = KERNEL_VIRTUAL_BASE;

    /* The kernel's code, named for the panic's call stack: a return address outside it is not the kernel's. */
    .text : {
        kernelCodeStart = .;
        *(.text .text.*)
        /* Linux's __cpuidle functions, for its cpu_in_idle (arch/idle.h). */
        cpuidleTextStart = .;
        *(.cpuidle.text)
        cpuidleTextEnd = .;
        kernelCodeEnd = .;
    } :text

    . = ALIGN(CONSTANT(MAXPAGESIZE));

    /* Each kind's bounds, page-aligned, so the kernel's own page tables give each its protection (mm/kernel_image.h). */
    .rodata : {
        kernelRodataStart = .;
        *(.rodata .rodata.*)
    } :rodata

    /* The per-core template (arch/per_core.h): read-only, so only a core's copy is ever written. Before .data, whose
       .data.* would take it. */
    .data..percore : {
        perCoreStart = .;
        KEEP(*(.data..percore))
        perCoreEnd = .;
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
        /* The boot core's copy of the per-core template, aligned as it, so each variable keeps its alignment. */
        . = ALIGN(ALIGNOF(.data..percore));
        perCoreBootCopy = .;
        . += SIZEOF(.data..percore);
        kernelBssEnd = .;
        . = ALIGN(CONSTANT(MAXPAGESIZE));
        kernelDataEnd = .;
    } :data

    /* The other cores' copies come from the page allocator, page-aligned. */
    ASSERT(ALIGNOF(.data..percore) <= 4096, "a per-core variable aligned past a page")

    /DISCARD/ : {
        *(.eh_frame*)
        *(.note .note.*)
    }
}
