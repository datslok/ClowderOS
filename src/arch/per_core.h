// Data each core keeps for itself, as Linux's per-CPU section (docs/research/SMP.md, docs/architecture/per-core.md).
// A system declares its variable PER_CORE, static in its own .c file; the linker gathers them into one section, a
// template never written, read-only, so a plain access (a forgotten THIS_CORE) faults. Each core runs on its own copy
// of the template, its GS base the copy's distance from it, so %gs: and the variable's address reach the copy.
#pragma once

#include <stddef.h>
#include <stdint.h>

#define PER_CORE [[gnu::section(".data..percore")]]

// The running core's copy, as an lvalue: one %gs-relative instruction (Linux's this_cpu_read and this_cpu_write). A
// read-modify-write such as ++ is one instruction too, so an interrupt on the same core cannot tear it.
#define THIS_CORE(name) (*(__seg_gs typeof(name) *)(uintptr_t)&(name))

// A pointer to the running core's copy, for code that takes one (Linux's this_cpu_ptr): valid while the code cannot
// move to another core, so with interrupts off, in a handler, or (as now) with no scheduler.
#define THIS_CORE_POINTER(name) ((typeof(name) *)perCoreThis(&(name)))

// The running core's copy's distance from the template (Linux's this_cpu_off), and its number, 0 for the boot core
// (Linux's cpu_number).
PER_CORE extern uintptr_t perCoreOffset;
PER_CORE extern unsigned perCoreNumber;

// The template's address moved to the running core's copy: one add from %gs, as Linux's. In assembly, so the compiler
// cannot take the result for a pointer into the template.
static inline void *perCoreThis(void *variable) {
    __asm__("add %%gs:%1, %0" : "+r"(variable) : "m"(perCoreOffset));
    return variable;
}

static inline unsigned thisCoreNumber(void) {
    return THIS_CORE(perCoreNumber);
}

// The template's bytes, from the linker script.
size_t perCoreSize(void);

// Fills copy (perCoreSize bytes, aligned as the template, at most a page) from the template for core number and
// returns its offset, the value its GS base takes.
uintptr_t perCoreMake(void *copy, unsigned number);

// Points this core's GS at the copy at offset; IA32_KERNEL_GS_BASE zeroed, as FreeBSD, for swapgs later. Once the
// core's GDT is loaded: loading GS's null selector clears GS's base on Intel.
void perCoreUse(uintptr_t offset);

// Variable's place in the copy at offset, for the boot core filling a core's copy before that core runs (Linux's
// per_cpu_ptr, by offset).
static inline void *perCoreIn(uintptr_t offset, void *variable) {
    return (char *)variable + offset;
}

// The boot core's copy made from the template in .bss and GS pointed at it; IA32_KERNEL_GS_BASE zeroed, as FreeBSD,
// for swapgs later. First thing on the boot core, once its GDT is loaded: loading GS's null selector clears GS's base
// on Intel.
void perCoreStartBoot(void);

// The boot's check that THIS_CORE and THIS_CORE_POINTER reach the boot core's copy, never the template: 0, or
// -EFAULT.
int perCoreCheck(void);
