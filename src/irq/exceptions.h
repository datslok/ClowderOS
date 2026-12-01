// The CPU's exceptions caught (docs/architecture/interrupts.md): the interrupt table filled with the entry stubs and
// loaded, and what the kernel does with each exception: for now, every one is a panic naming it.
#pragma once

// Linux's name for an exception (arch/x86/kernel/traps.c), the SDM's where Linux has none; "reserved exception" for
// the vectors the CPU keeps, "unexpected interrupt" for 32-255 until the APIC gives them work.
const char *exceptionName(unsigned vector);

// The one interrupt table, filled and loaded on this core.
void exceptionsStart(void);
