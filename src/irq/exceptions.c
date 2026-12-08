#include "irq/exceptions.h"

#include "arch/cpu.h"
#include "arch/gdt.h"
#include "arch/page.h"
#include "arch/paging.h"
#include "arch/per_core.h"
#include "arch/preempt.h"
#include "arch/sections.h"
#include "arch/syscall.h"
#include "arch/user_access.h"
#include "irq/vectors.h"
#include "lib/errno.h"
#include "lib/format.h"
#include "lib/symbols.h"
#include "log/log.h"
#include "log/panic.h"
#include "mm/entry_area.h"
#include "mm/vmalloc.h"

// Linux's words (do_error_trap's and die's strings); 7, 18, 20, 21 and 28-30 the SDM's and APM's, as the Linux files
// read hold no string for them.
static const char *const NAMES[EXCEPTION_VECTORS] = {
    [0] = "divide error",
    [1] = "debug",
    [2] = "NMI",
    [3] = "int3",
    [4] = "overflow",
    [5] = "bounds",
    [6] = "invalid opcode",
    [7] = "device not available",
    [8] = "double fault",
    [9] = "coprocessor segment overrun",
    [10] = "invalid TSS",
    [11] = "segment not present",
    [12] = "stack segment",
    [13] = "general protection fault",
    [14] = "page fault",
    [15] = "spurious",
    [16] = "fpu exception",
    [17] = "alignment check",
    [18] = "machine check",
    [19] = "simd exception",
    [20] = "virtualization exception",
    [21] = "control protection fault",
    [28] = "hypervisor injection",
    [29] = "VMM communication",
    [30] = "security exception",
};

const char *exceptionName(unsigned vector) {
    if (vector >= EXCEPTION_VECTORS) {
        return "unexpected interrupt";
    }
    return NAMES[vector] != nullptr ? NAMES[vector] : "reserved exception";
}

static const char *pageFaultReason(uint64_t code) {
    if ((code & PAGE_FAULT_PROTECTION) == 0) {
        return "not-present page";
    }
    if ((code & PAGE_FAULT_RESERVED) != 0) {
        return "reserved bit violation";
    }
    if ((code & PAGE_FAULT_KEY) != 0) {
        return "protection keys violation";
    }
    return (code & PAGE_FAULT_RMP) != 0 ? "RMP violation" : "permissions violation";
}

// Linux's show_fault_oops, kernel mode only until user mode comes. Linux tells no-execute from SMEP by the page's
// entry; a refused fetch is SMEP only in the user half, so the address's half says which here. uid 0: there is no
// other yet.
static void writePageFault(struct Log *log, uint64_t code, uint64_t address) {
    if ((code & (PAGE_FAULT_PROTECTION | PAGE_FAULT_FETCH)) == (PAGE_FAULT_PROTECTION | PAGE_FAULT_FETCH)) {
        if (address >= TOP_HALF_START) {
            logWriteTo(log, LOG_CRIT, "kernel tried to execute NX-protected page - exploit attempt? (uid: 0)");
        } else {
            logWriteTo(log, LOG_CRIT, "unable to execute userspace code (SMEP?) (uid: 0)");
        }
    }
    if (address < PAGE_SIZE) {
        logWriteTo(log, LOG_ALERT, "BUG: kernel NULL pointer dereference, address: %p", (void *)address);
    } else {
        logWriteTo(log, LOG_ALERT, "BUG: unable to handle page fault for address: %p", (void *)address);
    }
    const char *access = (code & PAGE_FAULT_FETCH) != 0   ? "instruction fetch"
                         : (code & PAGE_FAULT_WRITE) != 0 ? "write access"
                                                          : "read access";
    logWriteTo(log, LOG_ALERT, "#PF: %s %s in kernel mode", (code & PAGE_FAULT_USER) != 0 ? "user" : "supervisor",
               access);
    logWriteTo(log, LOG_ALERT, "#PF: error_code(0x%04llx) - %s", (unsigned long long)code, pageFaultReason(code));
}

// Linux's %pS: the symbol holding the address itself, as RIP is where the fault was, not a return address.
static void writeIp(struct Log *log, const struct InterruptFrame *frame, const struct SymbolTable *symbols) {
    char where[SYMBOL_TEXT_MAX];
    if (!symbolsDescribe(where, sizeof(where), symbols, frame->rip)) {
        logWriteTo(log, LOG_WARNING, "RIP: %04llx:%#llx", (unsigned long long)frame->cs,
                   (unsigned long long)frame->rip);
        return;
    }
    logWriteTo(log, LOG_WARNING, "RIP: %04llx:%s", (unsigned long long)frame->cs, where);
}

// Linux's show_opcodes: "%42ph <%02x> %21ph", the byte at RIP in angle brackets.
static void writeCode(struct Log *log, const struct ExceptionState *state) {
    uint64_t start = state->frame->rip - EXCEPTION_CODE_BEFORE;
    if (state->code == nullptr) {
        logWriteTo(log, LOG_WARNING, "Code: Unable to access opcode bytes at %#llx.", (unsigned long long)start);
        return;
    }
    char line[sizeof("Code: ") + EXCEPTION_CODE_SIZE * 3 + 2];
    size_t length = formatText(line, sizeof(line), "Code:");
    for (size_t index = 0; index < EXCEPTION_CODE_SIZE; index++) {
        const char *format = index == EXCEPTION_CODE_BEFORE ? " <%02x>" : " %02x";
        length += formatText(line + length, sizeof(line) - length, format, state->code[index]);
    }
    logWriteTo(log, LOG_WARNING, "%s", line);
}

// Linux's show_iret_regs and __show_regs, three registers a line.
static void writeRegisters(struct Log *log, const struct ExceptionState *state) {
    const struct InterruptFrame *frame = state->frame;
    logWriteTo(log, LOG_WARNING, "RSP: %04llx:%016llx EFLAGS: %08llx", (unsigned long long)frame->ss,
               (unsigned long long)frame->rsp, (unsigned long long)frame->rflags);
    const char *const names[] = {"RAX", "RBX", "RCX", "RDX", "RSI", "RDI", "RBP", "R08",
                                 "R09", "R10", "R11", "R12", "R13", "R14", "R15"};
    const uint64_t values[] = {frame->rax, frame->rbx, frame->rcx, frame->rdx, frame->rsi,
                               frame->rdi, frame->rbp, frame->r8,  frame->r9,  frame->r10,
                               frame->r11, frame->r12, frame->r13, frame->r14, frame->r15};
    for (size_t index = 0; index < sizeof(values) / sizeof(values[0]); index += 3) {
        logWriteTo(log, LOG_WARNING, "%s: %016llx %s: %016llx %s: %016llx", names[index],
                   (unsigned long long)values[index], names[index + 1], (unsigned long long)values[index + 1],
                   names[index + 2], (unsigned long long)values[index + 2]);
    }
    logWriteTo(log, LOG_WARNING, "FS:  %016llx(%04x) GS:%016llx(%04x) knlGS:%016llx", (unsigned long long)state->fsBase,
               state->fs, (unsigned long long)state->gsBase, state->gs, (unsigned long long)state->kernelGsBase);
    logWriteTo(log, LOG_WARNING, "CS:  %04llx DS: %04x ES: %04x CR0: %016llx", (unsigned long long)frame->cs, state->ds,
               state->es, (unsigned long long)state->cr0);
    logWriteTo(log, LOG_WARNING, "CR2: %016llx CR3: %016llx CR4: %016llx", (unsigned long long)state->cr2,
               (unsigned long long)state->cr3, (unsigned long long)state->cr4);
}

static void writeContext(struct Log *log, const struct ExceptionState *state, const struct SymbolTable *symbols) {
    writeIp(log, state->frame, symbols);
    writeCode(log, state);
    writeRegisters(log, state);
}

const struct GuardedStack *exceptionGuardHit(const struct GuardedStack *stacks, size_t count, uint64_t address) {
    for (size_t index = 0; index < count; index++) {
        if (address < stacks[index].bottom && address >= stacks[index].bottom - PAGE_SIZE) {
            return &stacks[index];
        }
    }
    return nullptr;
}

const struct GuardedStack *exceptionStackOf(const struct GuardedStack *stacks, size_t count, uint64_t address) {
    for (size_t index = 0; index < count; index++) {
        if (address >= stacks[index].bottom && address < stacks[index].top) {
            return &stacks[index];
        }
    }
    return nullptr;
}

// What the fault dies as in Linux's die(): an overflow as "stack guard page" with error code 0, a page fault as
// "Oops", the rest by their names; a page fault's or double fault's own lines first.
static const char *writeCause(struct Log *log, const struct ExceptionState *state) {
    const struct InterruptFrame *frame = state->frame;
    if (state->guardHit != nullptr) {
        logWriteTo(log, LOG_EMERG, "BUG: %s stack guard page was hit at %p (stack is %p..%p)", state->guardHit->name,
                   (void *)state->cr2, (void *)state->guardHit->bottom, (void *)state->guardHit->top);
        return "stack guard page";
    }
    if (frame->vector == VECTOR_PAGE_FAULT) {
        writePageFault(log, frame->errorCode, state->cr2);
        return "Oops";
    }
    if (frame->vector == VECTOR_DOUBLE_FAULT) {
        logWriteTo(log, LOG_EMERG, "PANIC: double fault, error_code: 0x%llx", (unsigned long long)frame->errorCode);
    }
    return exceptionName((unsigned)frame->vector);
}

void exceptionReport(struct Log *log, const struct ExceptionState *state, const struct SymbolTable *symbols) {
    const struct InterruptFrame *frame = state->frame;
    const char *cause = writeCause(log, state);
    uint64_t errorCode = state->guardHit != nullptr ? 0 : frame->errorCode;
    // Linux's __die_header; [#1], as the first oops panics.
    logWriteTo(log, LOG_WARNING, "Oops: %s: %04llx [#1]", cause, (unsigned long long)(errorCode & 0xffff));
    writeContext(log, state, symbols);
}

// One table for every core, a page of its own, read-only once the boot has given the IST's gates their stacks, as
// Linux's: a stray or hostile write cannot point an exception elsewhere.
RO_AFTER_INIT static alignas(PAGE_SIZE) struct IdtGate idt[IDT_VECTORS];

void exceptionsStart(void) {
    idtFill(idt, (uintptr_t)interruptStubs);
    idtLoad(idt);
}

// A core's own stacks: a guard is hit on the core whose stack overflowed, so each looks only at its own.
struct WatchedStacks {
    struct GuardedStack stacks[EXCEPTION_STACKS_WATCHED];
    size_t count;
    // The running thread's stack's place plus 1, 0 before the first.
    size_t taskPlace;
};
PER_CORE static struct WatchedStacks watched;

void exceptionsWatchStack(const char *name, uintptr_t bottom, uintptr_t top) {
    struct WatchedStacks *mine = THIS_CORE_POINTER(watched);
    if (mine->count < EXCEPTION_STACKS_WATCHED) {
        mine->stacks[mine->count++] = (struct GuardedStack){.name = name, .bottom = bottom, .top = top};
    }
}

void exceptionsWatchTask(uintptr_t bottom, uintptr_t top) {
    struct WatchedStacks *mine = THIS_CORE_POINTER(watched);
    if (mine->taskPlace == 0) {
        exceptionsWatchStack("TASK", bottom, top);
        mine->taskPlace = mine->count;
        return;
    }
    mine->stacks[mine->taskPlace - 1].bottom = bottom;
    mine->stacks[mine->taskPlace - 1].top = top;
}

uintptr_t exceptionsStackTop(uintptr_t address) {
    const struct WatchedStacks *mine = THIS_CORE_POINTER(watched);
    const struct GuardedStack *stack = exceptionStackOf(mine->stacks, mine->count, address);
    return stack != nullptr ? stack->top : 0;
}

// Linux's IST stacks and their names (arch/x86/kernel/dumpstack_64.c).
static const struct {
    unsigned vector;
    unsigned ist;
    const char *name;
} IST_STACKS[] = {
    {.vector = VECTOR_DOUBLE_FAULT, .ist = IST_DOUBLE_FAULT, .name = "#DF"},
    {.vector = VECTOR_NMI, .ist = IST_NMI, .name = "NMI"},
    {.vector = VECTOR_DEBUG, .ist = IST_DEBUG, .name = "#DB"},
    {.vector = VECTOR_MACHINE_CHECK, .ist = IST_MACHINE_CHECK, .name = "#MC"},
};
static constexpr size_t IST_STACK_COUNT = sizeof(IST_STACKS) / sizeof(IST_STACKS[0]);

// With page-table isolation, the core's part of the doorway (mm/entry_area.h), its entry stack made for it and its top
// put in tables' RSP0; bottoms the IST stacks' addresses there. 0, or an error with nothing kept.
static int addEntryArea(struct CpuTables *tables, unsigned number, void *const stacks[IST_STACK_COUNT],
                        uintptr_t bottoms[IST_STACK_COUNT]) {
    static_assert(IST_STACK_COUNT == ENTRY_AREA_IST_STACKS);
    static_assert(EXCEPTION_STACK_SIZE == ENTRY_AREA_IST_PAGES * PAGE_SIZE);
    struct EntryAreas *areas = entryAreasKernel();
    if (areas == nullptr) {
        return 0;
    }
    void *entryStack = vzalloc(PAGE_SIZE);
    if (entryStack == nullptr) {
        return -ENOMEM;
    }
    struct EntryAreaCore core = {
        .number = number,
        .tables = (uintptr_t)tables,
        .entryStack = (uintptr_t)entryStack,
    };
    for (size_t index = 0; index < IST_STACK_COUNT; index++) {
        core.istStacks[index] = (uintptr_t)stacks[index];
    }
    uint64_t start = 0;
    int error = entryAreasAddCore(areas, &core, &start);
    if (error != 0) {
        vfree(entryStack);
        return error;
    }
    for (size_t index = 0; index < IST_STACK_COUNT; index++) {
        bottoms[index] = entryAreaIstStack(start, index);
    }
    static_assert(ENTRY_AREA_TABLES_PAGE == ENTRY_AREA_STACK_PAGE + 1);
    tables->tss.rsp[0] = entryAreaTables(start);
    return 0;
}

// Page-table isolation: this core's GDT, TSS and the IDT used through the entry area. The tables start where the entry
// stack ends, at RSP0.
static void useEntryArea(struct CpuTables *tables) {
    if (entryAreasKernel() != nullptr) {
        cpuTablesUseAt(tables, tables->tss.rsp[0]);
        idtLoad((const struct IdtGate *)ENTRY_AREA_START);
    }
}

static void freeStacks(void *const stacks[IST_STACK_COUNT]) {
    for (size_t index = 0; index < IST_STACK_COUNT; index++) {
        vfree(stacks[index]);
    }
}

int exceptionsMakeStacks(struct CpuTables *tables, uintptr_t gsBase, unsigned number) {
    void *stacks[IST_STACK_COUNT] = {};
    for (size_t index = 0; index < IST_STACK_COUNT; index++) {
        // Zeroed: the NMI's entry keeps a flag on its stack that must start clear.
        stacks[index] = vzalloc(EXCEPTION_STACK_SIZE);
        if (stacks[index] == nullptr) {
            freeStacks(stacks);
            return -ENOMEM;
        }
    }
    uintptr_t bottoms[IST_STACK_COUNT];
    for (size_t index = 0; index < IST_STACK_COUNT; index++) {
        bottoms[index] = (uintptr_t)stacks[index];
    }
    int error = addEntryArea(tables, number, stacks, bottoms);
    if (error != 0) {
        freeStacks(stacks);
        return error;
    }
    for (size_t index = 0; index < IST_STACK_COUNT; index++) {
        uintptr_t top = bottoms[index] + EXCEPTION_STACK_SIZE;
        *(uintptr_t *)(top - IST_GS_BASE_SLOT) = gsBase;
        tables->tss.ist[IST_STACKS[index].ist - 1] = top - IST_TOP_RESERVE;
    }
    return 0;
}

void exceptionsWatchStacks(const struct CpuTables *tables) {
    for (size_t index = 0; index < IST_STACK_COUNT; index++) {
        uintptr_t top = tables->tss.ist[IST_STACKS[index].ist - 1] + IST_TOP_RESERVE;
        exceptionsWatchStack(IST_STACKS[index].name, top - EXCEPTION_STACK_SIZE, top);
    }
    if (entryAreasKernel() != nullptr) {
        exceptionsWatchStack("ENTRY_TRAMPOLINE", tables->tss.rsp[0] - PAGE_SIZE, tables->tss.rsp[0]);
    }
}

// Page-table isolation: every gate to the entries that switch tables, and the syscall entry with them.
static void isolateEntries(void) {
    for (unsigned vector = 0; vector < IDT_VECTORS; vector++) {
        const char *stub = interruptStubsIsolated + (size_t)vector * INTERRUPT_STUB_SIZE;
        idtMoveGate(idt, vector, (uintptr_t)(vector == VECTOR_NMI ? nmiEntryIsolated : stub));
    }
    entryIsolate();
}

int exceptionsStartStacks(struct CpuTables *tables, uintptr_t gsBase) {
    int error = exceptionsMakeStacks(tables, gsBase, 0);
    if (error == 0 && entryAreasKernel() != nullptr) {
        error = entryAreasAddIdt(entryAreasKernel(), (uintptr_t)idt);
    }
    if (error != 0) {
        return error;
    }
    for (size_t index = 0; index < IST_STACK_COUNT; index++) {
        if (IST_STACKS[index].vector == VECTOR_NMI) {
            idtSetGate(idt, VECTOR_NMI, (uintptr_t)nmiEntry, IST_NMI);
        } else {
            idtSetStack(idt, IST_STACKS[index].vector, IST_STACKS[index].ist);
        }
    }
    exceptionsWatchStacks(tables);
    // Every core's IST stacks hold their GS base from here on: other cores' are made with it before they start.
    entryIstHoldsGs();
    if (entryAreasKernel() != nullptr) {
        isolateEntries();
        useEntryArea(tables);
    }
    return 0;
}

void exceptionsStartCore(struct CpuTables *tables) {
    idtLoad(idt);
    useEntryArea(tables);
    exceptionsWatchStacks(tables);
}

// The code bytes only when all of them are the kernel's code, which is mapped and readable.
static const unsigned char *codeAround(uint64_t rip, const struct PanicSetup *setup) {
    if (rip < setup->codeStart + EXCEPTION_CODE_BEFORE || rip + EXCEPTION_CODE_AFTER + 1 > setup->codeEnd) {
        return nullptr;
    }
    return (const unsigned char *)(rip - EXCEPTION_CODE_BEFORE);
}

// What the CPU holds now, around frame.
static struct ExceptionState stateOf(const struct InterruptFrame *frame, uint64_t cr2, const struct PanicSetup *setup) {
    return (struct ExceptionState){
        .frame = frame,
        .cr0 = cpuReadCr0(),
        .cr2 = cr2,
        .cr3 = cpuReadCr3(),
        .cr4 = cpuReadCr4(),
        .fsBase = cpuReadMsr(MSR_FS_BASE),
        .gsBase = cpuReadMsr(MSR_GS_BASE),
        .kernelGsBase = cpuReadMsr(MSR_KERNEL_GS_BASE),
        .ds = cpuReadDs(),
        .es = cpuReadEs(),
        .fs = cpuReadFs(),
        .gs = cpuReadGs(),
        .code = codeAround(frame->rip, setup),
    };
}

void exceptionShowRegisters(struct Log *log, const struct InterruptFrame *frame) {
    const struct PanicSetup *setup = panicCurrentSetup();
    struct ExceptionState state = stateOf(frame, cpuReadCr2(), setup);
    writeContext(log, &state, setup->symbols);
    // Linux's show_regs: no trace of user code, whose frames lie in user memory the kernel does not walk (SMAP).
    if ((frame->cs & 3) != 0) {
        return;
    }
    uintptr_t returnAddresses[PANIC_FRAMES_MAX];
    size_t count = panicWalk(frame->rbp, returnAddresses);
    panicWriteCallTrace(log, LOG_WARNING, returnAddresses, count, setup->symbols);
}

// Read-only once the boot has set it, as the IDT: a stray write cannot send an #MC elsewhere.
RO_AFTER_INIT static void (*machineCheck)(struct InterruptFrame *frame);

void exceptionsSetMachineCheck(void (*handler)(struct InterruptFrame *frame)) {
    machineCheck = handler;
}

RO_AFTER_INIT static ExceptionUserFault *userFault;

void exceptionsSetUserFault(ExceptionUserFault *handler) {
    userFault = handler;
}

RO_AFTER_INIT static ExceptionPageFault *pageFault;

void exceptionsSetPageFault(ExceptionPageFault *handler) {
    pageFault = handler;
}

RO_AFTER_INIT static struct {
    const struct ExceptionTableEntry *entries;
    size_t count;
} fixups;

void exceptionsSetFixups(const struct ExceptionTableEntry *entries, size_t count) {
    fixups.entries = entries;
    fixups.count = count;
}

// Linux's checks in do_user_addr_fault before any fixup: a reserved bit set in a page table (pgtable_bad), or SMAP
// refusing an access the kernel never opened with STAC.
static bool pageFaultFixable(const struct InterruptFrame *frame, uint64_t cr2) {
    if ((frame->errorCode & PAGE_FAULT_RESERVED) != 0) {
        return false;
    }
    bool smapRefused = userAccessSmap && pageIsUserHalf(cr2) && (frame->errorCode & PAGE_FAULT_USER) == 0 &&
                       (frame->rflags & CPU_FLAGS_ALIGNMENT_CHECK) == 0;
    return !smapRefused;
}

bool exceptionsHasFixup(uint64_t rip) {
    return exceptionTableFixup(fixups.entries, fixups.count, rip) != 0;
}

bool exceptionsFixup(struct InterruptFrame *frame, uint64_t cr2) {
    if ((frame->cs & 3) != 0) {
        return false;
    }
    if (frame->vector == VECTOR_PAGE_FAULT ? !pageFaultFixable(frame, cr2)
                                           : frame->vector != VECTOR_GENERAL_PROTECTION) {
        return false;
    }
    uintptr_t fixup = exceptionTableFixup(fixups.entries, fixups.count, frame->rip);
    if (fixup == 0) {
        return false;
    }
    frame->rip = fixup;
    return true;
}

// pageFaultFixable's SMAP test never holds from user mode, as the error code has the user bit.
bool exceptionsPageFault(struct InterruptFrame *frame, uint64_t cr2) {
    return frame->vector == VECTOR_PAGE_FAULT && pageFault != nullptr && pageIsUserHalf(cr2) &&
           pageFaultFixable(frame, cr2) && pageFault(frame, cr2);
}

// A fault user code raised, on its thread's stack: the higher layer's, never the kernel's oops. A #DF or #MC is the
// machine's or the kernel's trouble, whoever ran.
static bool isUserFault(const struct InterruptFrame *frame) {
    return frame->vector < EXCEPTION_VECTORS && (frame->cs & 3) != 0 && frame->vector != VECTOR_DOUBLE_FAULT &&
           frame->vector != VECTOR_MACHINE_CHECK && userFault != nullptr;
}

// CR2 first, before anything could fault and change it; every line prints from here on, then the panic, its call
// stack walked from the faulting function's frame. An NMI reaches here only before its own entry has its stack
// (exceptionsStartStacks): ignored then, as Linux ignores NMIs before its IDT is whole (early_fixup_exception).
// A device's or another core's interrupt in Linux's irq_enter and irq_exit: counted as a hard interrupt, so nothing it
// runs switches threads; a switch it asked for (the slice's timer) is taken on the return.
static bool dispatchCounted(struct InterruptFrame *frame) {
    preemptCountAdd(HARDIRQ_OFFSET);
    bool handled = irqDispatch(frame);
    preemptCountAdd(-HARDIRQ_OFFSET);
    return handled;
}

void interruptDispatch(struct InterruptFrame *frame) {
    uint64_t cr2 = cpuReadCr2();
    if (frame->vector == VECTOR_NMI) {
        return;
    }
    if (frame->vector >= EXCEPTION_VECTORS && dispatchCounted(frame)) {
        preemptOnInterruptReturn(frame->rflags);
        return;
    }
    if (frame->vector == VECTOR_MACHINE_CHECK && machineCheck != nullptr) {
        machineCheck(frame);
        return;
    }
    if (exceptionsPageFault(frame, cr2)) {
        return;
    }
    if (isUserFault(frame)) {
        userFault(frame, cr2);
        return;
    }
    if (exceptionsFixup(frame, cr2)) {
        return;
    }
    logPanicMode(&kernelLog);
    const struct PanicSetup *setup = panicCurrentSetup();
    struct ExceptionState state = stateOf(frame, cr2, setup);
    if (frame->vector == VECTOR_DOUBLE_FAULT || frame->vector == VECTOR_PAGE_FAULT) {
        const struct WatchedStacks *mine = THIS_CORE_POINTER(watched);
        state.guardHit = exceptionGuardHit(mine->stacks, mine->count, cr2);
    }
    exceptionReport(&kernelLog, &state, setup->symbols);
    if (state.guardHit != nullptr) {
        panicFrom(frame->rbp, "%s stack guard hit", state.guardHit->name);
    }
    panicFrom(frame->rbp, "Fatal exception");
}
