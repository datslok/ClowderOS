// The CPU's exceptions caught (docs/architecture/interrupts.md): the interrupt table filled with the entry stubs and
// loaded, and what the kernel does with each exception: one in user code goes to the user-fault hook (the thread
// dies of Linux's signal, irq/user_fault.h); one in the kernel is fatal, Linux's oops lines on the log, then a panic
// whose call stack starts at the faulting function. Vectors 32-255 go to their handlers (irq/vectors.h); one nothing
// answers is fatal the same way.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "arch/idt.h"
#include "lib/extable.h"

// Declared only, so including this header leaves a file's LOG_PREFIX to it (log/log.h).
struct Log;
struct SymbolTable;

// The CPU's exceptions, 0-31, and the vectors the kernel tells apart.
static constexpr unsigned EXCEPTION_VECTORS = 32;
static constexpr unsigned VECTOR_DEBUG = 1;
static constexpr unsigned VECTOR_NMI = 2;
static constexpr unsigned VECTOR_DOUBLE_FAULT = 8;
static constexpr unsigned VECTOR_GENERAL_PROTECTION = 13;
static constexpr unsigned VECTOR_PAGE_FAULT = 14;
static constexpr unsigned VECTOR_MACHINE_CHECK = 18;

// Linux's name for an exception (arch/x86/kernel/traps.c), the SDM's where Linux has none; "reserved exception" for
// the vectors the CPU keeps, "unexpected interrupt" for 32-255, reported only before the APIC answers them.
const char *exceptionName(unsigned vector);

// The bytes around RIP the report shows, Linux's PROLOGUE_SIZE and EPILOGUE_SIZE.
static constexpr size_t EXCEPTION_CODE_BEFORE = 42;
static constexpr size_t EXCEPTION_CODE_AFTER = 21;
static constexpr size_t EXCEPTION_CODE_SIZE = EXCEPTION_CODE_BEFORE + 1 + EXCEPTION_CODE_AFTER;

// A stack whose guard page, the unmapped page below its bottom, a fault's address may name: an overflow.
struct GuardedStack {
    // Linux's names: "TASK" for a thread's, "#DF", "NMI", "#DB", "#MC" for the IST's, "ENTRY_TRAMPOLINE" for page-table
    // isolation's entry stack.
    const char *name;
    uintptr_t bottom;
    uintptr_t top;
};

// The stack of count whose guard page holds address; nullptr for none.
const struct GuardedStack *exceptionGuardHit(const struct GuardedStack *stacks, size_t count, uint64_t address);

// The stack of count holding address, from its bottom to below its top; nullptr for none.
const struct GuardedStack *exceptionStackOf(const struct GuardedStack *stacks, size_t count, uint64_t address);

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
    // The stack whose guard page CR2 names, for a #DF or #PF; nullptr for none.
    const struct GuardedStack *guardHit;
};

// Linux's oops lines for a kernel fault, on log: an overflow's stack named (traps.c's handle_stack_overflow), else a
// page fault's lines (fault.c's show_fault_oops) or a double fault's; "Oops: <name>: <error code> [#1]", RIP named
// from symbols, the code around it, the registers and control registers.
void exceptionReport(struct Log *log, const struct ExceptionState *state, const struct SymbolTable *symbols);

// Linux's show_regs for an interrupted context that goes on (an NMI's IOCHK, an NMI backtrace): the RIP line, the code
// and the registers, as the oops shows them, read now on this core, then its call trace, walked from its frame; none
// for user code, whose frames are user memory.
void exceptionShowRegisters(struct Log *log, const struct InterruptFrame *frame);

// What an #MC runs from now on (mce/kernel_mce.h, a layer above): set before CR4.MCE and before the data read-only
// after init is sealed. Until then an #MC is reported and fatal as any exception.
void exceptionsSetMachineCheck(void (*handler)(struct InterruptFrame *frame));

// What a fault in user code runs (syscall/kernel_syscall.h, a layer above), on the thread's stack with interrupts
// off, cr2 read first: Linux's force_sig, the signal noted for the way back to user mode. Until it is set, such a
// fault is reported and fatal as a kernel one.
typedef void ExceptionUserFault(struct InterruptFrame *frame, uint64_t cr2);
void exceptionsSetUserFault(ExceptionUserFault *handler);

// What a page fault at a user address runs first (syscall/kernel_syscall.h), Linux's do_user_addr_fault past its oops
// checks: from user mode, and from kernel mode where the fault is no reserved bit and no SMAP refusal (a copy from
// user memory). True when it dealt with the fault, a page mapped or the thread marked to die; false sends it on to the
// user fault's signal, or to the exception table and the oops.
typedef bool ExceptionPageFault(struct InterruptFrame *frame, uint64_t cr2);
void exceptionsSetPageFault(ExceptionPageFault *handler);

// The dispatch's step before the user fault and the exception table: true when frame is a page fault at user
// address cr2 that the page fault handler, called as above, dealt with.
bool exceptionsPageFault(struct InterruptFrame *frame, uint64_t cr2);

// The kernel's exception table (lib/extable.h), sorted, set once by the boot (init/, which has the linker's bounds).
void exceptionsSetFixups(const struct ExceptionTableEntry *entries, size_t count);

// Linux's fixup_exception from its page fault and #GP handlers: a kernel fault at an instruction the table names goes
// on at its fixup (frame's RIP moved), true. Never a page fault on a user address with AC clear where SMAP is on: a
// kernel bug, not a user's bad pointer, so it oopses as Linux's do_user_addr_fault; nor one on a reserved bit.
bool exceptionsFixup(struct InterruptFrame *frame, uint64_t cr2);

// Linux's search_exception_tables: kernel code at rip has a fixup, a copy from user memory, whose page fault may wait
// for its space's lock.
bool exceptionsHasFixup(uint64_t rip);

// The one interrupt table, filled and loaded on this core, every gate on the stack the exception came in on.
void exceptionsStart(void);

// The most stacks a guard hit is looked for in, a core: its task, entry and four IST stacks, room for more.
static constexpr size_t EXCEPTION_STACKS_WATCHED = 8;

// Adds a stack of this core's whose guard page a #DF or #PF on it is checked against; past EXCEPTION_STACKS_WATCHED
// it is not watched.
void exceptionsWatchStack(const char *name, uintptr_t bottom, uintptr_t top);

// The running thread's stack, Linux's "TASK": watched in place of the one before, so the scheduler calls it at each
// switch (two stores). The first call adds it.
void exceptionsWatchTask(uintptr_t bottom, uintptr_t top);

// The top of this core's watched stack holding address, 0 for none: the panic's walk's bound (log/panic.h).
uintptr_t exceptionsStackTop(uintptr_t address);

struct CpuTables;

// On vmalloc: a stack for #DF, NMI, #DB and #MC each, zeroed, a guard page below it (vmalloc leaves one after every
// range, and below a range lies another's guard or free space), the core's GS base gsBase in its top word
// (IST_TOP_RESERVE), its start below that in tables' TSS. For any core's tables. With page-table isolation, core
// number's entry area too (mm/entry_area.h), the stacks' starts there and RSP0 its entry stack. 0, or an error
// (-ENOMEM) with nothing taken.
int exceptionsMakeStacks(struct CpuTables *tables, uintptr_t gsBase, unsigned number);

// Watches, on this core, the stacks whose tops are in tables' TSS.
void exceptionsWatchStacks(const struct CpuTables *tables);

// The boot core's: its stacks made with its GS base, then each gate moved onto its stack (the NMI's to its own entry,
// nmiEntry, which needs that stack; nmiStart first), and the stacks watched; from then on the entries trust the
// stacks' GS words (arch/syscall.h's entryIstGs). With page-table isolation the gates then move to the entries that
// switch tables, and the tables are used through the entry area. 0, or -ENOMEM with the gates left as they were.
int exceptionsStartStacks(struct CpuTables *tables, uintptr_t gsBase);

// Another core's: the one interrupt table loaded, its gates already on their stacks, and the IST stacks in its
// tables (exceptionsMakeStacks) watched. Once tables are loaded.
void exceptionsStartCore(struct CpuTables *tables);
