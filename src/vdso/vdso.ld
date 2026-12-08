/* The vDSO, a shared library linked at 0 that runs wherever the kernel maps it, as Linux's vdso-layout.lds.S: one
   segment, read and execute, the headers first. Nothing relocates it, so a stored address stops the link. */
OUTPUT_FORMAT(elf64-x86-64)

/* A library has no entry point, so its header's field tells the kernel where the core's number is read (getcpu.S). */
ENTRY(vdsoReadCore)

PHDRS {
    text         PT_LOAD FLAGS(5) FILEHDR PHDRS;
    dynamic      PT_DYNAMIC FLAGS(4);
    note         PT_NOTE FLAGS(4);
    eh_frame_hdr PT_GNU_EH_FRAME FLAGS(4);
    stack        PT_GNU_STACK FLAGS(6);
}

SECTIONS {
    /* The clock's page (time/clock_page.h), mapped just below the library (proc/exec.c). */
    vdsoClockPage = . - 0x1000;
    . = SIZEOF_HEADERS;

    .hash : { *(.hash) } :text
    .gnu.hash : { *(.gnu.hash) }
    .dynsym : { *(.dynsym) }
    .dynstr : { *(.dynstr) }
    .gnu.version : { *(.gnu.version) }
    .gnu.version_d : { *(.gnu.version_d) }
    .dynamic : { *(.dynamic) } :text :dynamic
    .rodata : { *(.rodata .rodata.*) } :text
    .note : { *(.note .note.*) } :text :note
    .eh_frame_hdr : { *(.eh_frame_hdr) } :text :eh_frame_hdr
    .eh_frame : { KEEP(*(.eh_frame)) } :text
    .text : { *(.text .text.*) } :text

    .rela.dyn : { *(.rela.dyn) }
    .relr.dyn : { *(.relr.dyn) }
    .got : { *(.got .got.*) }
    .data : { *(.data .data.* .bss .bss.*) }
    ASSERT(SIZEOF(.rela.dyn) + SIZEOF(.relr.dyn) == 0, "the vDSO needs relocations")
    ASSERT(SIZEOF(.got) + SIZEOF(.data) == 0, "the vDSO has data of its own")
}

/* What programs see. */
VERSION {
    LINUX_2.6 {
    global:
        clock_gettime;
        __vdso_clock_gettime;
        gettimeofday;
        __vdso_gettimeofday;
        time;
        __vdso_time;
        clock_getres;
        __vdso_clock_getres;
        getcpu;
        __vdso_getcpu;
        getrandom;
        __vdso_getrandom;
    local: *;
    };
}
