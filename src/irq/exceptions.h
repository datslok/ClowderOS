// The CPU's exceptions caught (docs/architecture/interrupts.md): the interrupt table filled with the entry stubs and
// loaded, and what the kernel does with each exception: for now every one is fatal, Linux's oops lines on the log,
// then a panic whose call stack starts at the faulting function.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "arch/idt.h"

// Declared only, so including this header leaves a file's LOG_PREFIX to it (log/log.h).
struct Log;
struct SymbolTable;

// Linux's name for an exception (arch/x86/kernel/traps.c), the SDM's where Linux has none; "reserved exception" for
// the vectors the CPU keeps, "unexpected interrupt" for 32-255 until the APIC gives them work.
const char *exceptionName(unsigned vector);

// The bytes around RIP the report shows, Linux's PROLOGUE_SIZE and EPILOGUE_SIZE.
static constexpr size_t EXCEPTION_CODE_BEFORE = 42;
static constexpr size_t EXCEPTION_CODE_AFTER = 21;
static constexpr size_t EXCEPTION_CODE_SIZE = EXCEPTION_CODE_BEFORE + 1 + EXCEPTION_CODE_AFTER;

// What the report shows of a fault: the stubs' frame and what the CPU held when it came.
struct ExceptionState {
    const struct InterruptFrame *frame;
    uint64_t cr0;
    uint64_t cr2;
    uint64_t cr3;
    uint64_t cr4;
    uint64_t fsBase;
    uint64_t gsBase;
    uint64_t kernelGsBase;
    uint16_t ds;
    uint16_t es;
    uint16_t fs;
    uint16_t gs;
    // EXCEPTION_CODE_SIZE bytes from RIP less EXCEPTION_CODE_BEFORE; none when they are not all the kernel's code,
    // as reading elsewhere could fault again.
    const unsigned char *code;
};

// Linux's oops lines for a kernel fault, on log: a page fault's lines (fault.c's show_fault_oops), "Oops: <name>:
// <error code> [#1]", RIP named from symbols, the code around it, the registers and control registers.
void exceptionReport(struct Log *log, const struct ExceptionState *state, const struct SymbolTable *symbols);

// The one interrupt table, filled and loaded on this core.
void exceptionsStart(void);
