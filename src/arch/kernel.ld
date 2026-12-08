/* Where the kernel's pieces go in memory: linked at the bottom of the top 2 GiB, which the loader slides it within
   (position-independent, its stored addresses fixed by the loader); one program header per kind of permission, so
   pages get the right protection. */
OUTPUT_FORMAT(elf64-x86-64)
ENTRY(kernelMain)

/* Permissions stated, not taken from the sections: the per-core template is writable data to the compiler, yet lies
   in the read-only segment. 5 read and execute, 4 read, 6 read and write. */
PHDRS {
    text    PT_LOAD FLAGS(5);
    rodata  PT_LOAD FLAGS(4);
    data    PT_LOAD FLAGS(6);
    dynamic PT_DYNAMIC FLAGS(4);
}

SECTIONS {
    /* The Makefile's KERNEL_VIRTUAL_BASE, its one home (--defsym). */
    . = KERNEL_VIRTUAL_BASE;

    /* The kernel's code, named for the panic's call stack: a return address outside it is not the kernel's. */
    .text : {
        kernelCodeStart = .;
        /* The entries' code (arch/asm.h's ENTRY_TEXT), whole pages with nothing else in them. */
        entryTextStart = .;
        *(.entry.text)
        *(.entry.text.*)
        . = ALIGN(CONSTANT(MAXPAGESIZE));
        entryTextEnd = .;
        *(.text .text.*)
        /* Linux's __cpuidle functions, for its cpu_in_idle (arch/idle.h). */
        cpuidleTextStart = .;
        *(.cpuidle.text)
        cpuidleTextEnd = .;
        /* The jumps for calls by pointer ITS would reach (arch/retpoline.h), whole cache lines. Empty in the first
           link, which they and the lists below are made from: last, so they move no code. */
        . = ALIGN(64);
        itsJumpsStart = .;
        KEEP(*(.its_jumps))
        itsJumpsEnd = .;
        kernelCodeEnd = .;
    } :text

    . = ALIGN(CONSTANT(MAXPAGESIZE));

    /* Each kind's bounds, page-aligned, so the kernel's own page tables give each its protection (mm/kernel_image.h). */
    /* Constant tables holding addresses (.data.rel.ro) are read-only too: the loader fixes them before the kernel's
       own page tables make them so, and nothing writes them after. */
    .rodata : {
        kernelRodataStart = .;
        /* A whole page, mapped again as code where the CPU needs it (arch/safe_return.h). */
        KEEP(*(.safe_return))
        *(.rodata .rodata.*)
        *(.data.rel.ro .data.rel.ro.*)
        /* The places the boot may patch and the instructions for them (arch/patch.h). */
        . = ALIGN(4);
        patchSitesStart = .;
        KEEP(*(.patch_sites))
        patchSitesEnd = .;
        /* The branches to the thunks (arch/thunk_places.h). */
        retpolinePlacesStart = .;
        KEEP(*(.retpoline_places))
        retpolinePlacesEnd = .;
        returnPlacesStart = .;
        KEEP(*(.return_places))
        returnPlacesEnd = .;
        KEEP(*(.patch_code))
    } :rodata

    /* What the loader reads to slide the kernel (docs/architecture/build.md): the fixes for stored addresses, packed
       (RELR), and the table pointing at them. */
    .dynsym : { *(.dynsym) } :rodata
    .gnu.hash : { *(.gnu.hash) } :rodata
    .hash : { *(.hash) } :rodata
    .dynstr : { *(.dynstr) } :rodata
    .rela.dyn : { *(.rela.dyn) } :rodata
    .relr.dyn : { *(.relr.dyn) } :rodata
    .dynamic : { *(.dynamic) } :rodata :dynamic
    /* Code reaches every symbol directly, never through a table of addresses (-fdirect-access-external-data). */
    .got : { *(.got .got.*) } :rodata
    ASSERT(SIZEOF(.got) == 0, "a symbol reached through the GOT")

    /* The per-core template (arch/per_core.h): read-only, so only a core's copy is ever written. Before .data, whose
       .data.* would take it. The most aligned first, so the page of tables (arch/gdt.h) leaves no hole before it. */
    .data..percore : {
        perCoreStart = .;
        KEEP(*(SORT_BY_ALIGNMENT(.data..percore)))
        perCoreEnd = .;
    } :rodata

    . = ALIGN(CONSTANT(MAXPAGESIZE));

    kernelRodataEnd = .;

    /* First the data read-only once the kernel has started (RO_AFTER_INIT, arch/sections.h), pages of its own; then
       Limine's requests, kept though nothing refers to them (Limine reads them), its markers around them. */
    .data : {
        kernelDataStart = .;
        *(.data..ro_after_init)
        /* The exception table (lib/extable.h): sorted by the boot, then read-only with the rest. */
        . = ALIGN(4);
        exceptionTableStart = .;
        KEEP(*(__ex_table))
        exceptionTableEnd = .;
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
