// The interrupt table and the frame its entry stubs build (docs/research/INTERRUPTS.md). One table for every core;
// every vector a present interrupt gate to its own stub, so interrupts are off when a handler starts, as in Linux and
// the BSDs. Read by interrupt_stubs.S too, so its C parts are hidden from the assembler.
#pragma once

// The vectors whose exceptions push an error code, a bit each: 8, 10-14, 17, 21, 29, 30 (SDM table 7-1, APM 8.2).
// Linux's EXCEPTION_ERRCODE_MASK leaves out 21 and 30: right only while CET and SEV are off.
#define EXCEPTION_ERROR_CODES 0x60227d00

#define IDT_VECTORS 256
// Each entry stub's room: the stubs are an array at this stride, as Haiku's, so a vector's is found by arithmetic.
#define INTERRUPT_STUB_SIZE 16

// The IST's stacks, Linux's EXCEPTION_STKSZ (8 KiB) each; the NMI's entry tells its own stack by this size.
#define EXCEPTION_STACK_SIZE 8192
// Kept above where the TSS starts each IST stack: its top word holds the core's GS base, for an entry that may come
// while the user's is loaded (an NMI between swapgs and sysret) and so cannot trust GS, as FreeBSD keeps the core's
// pcpu at its NMI stack's top. 16 bytes, so the stack stays 16-aligned.
#define IST_TOP_RESERVE 16
#define IST_GS_BASE_SLOT 8

#ifndef __ASSEMBLER__

#include <stdint.h>

// The SDM's 64-bit gate (figure 7-8).
struct IdtGate {
    uint16_t offsetLow;
    uint16_t selector;
    // The IST's stack, 1-7, or 0 for none.
    uint8_t ist;
    // The type (0xE, an interrupt gate), the privilege that may raise it by int n, the present bit.
    uint8_t attributes;
    uint16_t offsetMiddle;
    uint32_t offsetHigh;
    uint32_t reserved;
};
static_assert(sizeof(struct IdtGate) == 16);

// What the stubs leave on the stack for interruptDispatch, lowest address first: the registers in Linux's pt_regs
// order, the vector, the error code (0 where the CPU pushes none), then the CPU's own five words. 176 bytes: the CPU
// aligns the stack to 16 before its push, so C is called with it aligned, without Linux's 8-byte alignment flag.
struct InterruptFrame {
    uint64_t r15;
    uint64_t r14;
    uint64_t r13;
    uint64_t r12;
    uint64_t rbp;
    uint64_t rbx;
    uint64_t r11;
    uint64_t r10;
    uint64_t r9;
    uint64_t r8;
    uint64_t rax;
    uint64_t rcx;
    uint64_t rdx;
    uint64_t rsi;
    uint64_t rdi;
    uint64_t vector;
    uint64_t errorCode;
    uint64_t rip;
    uint64_t cs;
    uint64_t rflags;
    uint64_t rsp;
    uint64_t ss;
};
static_assert(sizeof(struct InterruptFrame) % 16 == 0);

// The 256 stubs, INTERRUPT_STUB_SIZE bytes apart (interrupt_stubs.S).
extern const char interruptStubs[];
// The same and the NMI's entry with page-table isolation's switches (entry_isolated.S).
extern const char interruptStubsIsolated[];
extern const char nmiEntryIsolated[];

// The C entry every stub calls, on the stack the interrupt came in on; defined by irq/, the layer that handles them.
void interruptDispatch(struct InterruptFrame *frame);

// The NMI's own entry (interrupt_stubs.S), Linux's nested-NMI entry; its gate needs the NMI's IST stack.
extern const char nmiEntry[];

// What nmiEntry calls, once per NMI and once more for each nested one, never nested itself; defined by irq/.
void nmiDispatch(struct InterruptFrame *frame);

static inline bool exceptionHasErrorCode(unsigned vector) {
    return vector < 32 && (EXCEPTION_ERROR_CODES >> vector & 1) != 0;
}

// The IST's stacks in Linux's order (its IST_INDEX_DF and the rest, plus 1, as a gate counts them): the faults that
// must run on a known good stack, as they come when the stack in use may be the broken thing.
enum : uint8_t {
    IST_DOUBLE_FAULT = 1,
    IST_NMI = 2,
    IST_DEBUG = 3,
    IST_MACHINE_CHECK = 4,
};

// An interrupt gate to handler in the kernel's code segment, present; ist 0-7, privilege 0 or 3.
struct IdtGate idtGate(uintptr_t handler, unsigned ist, unsigned privilege);

// Every vector's gate to its stub, stubs + vector * INTERRUPT_STUB_SIZE; vectors 3 and 4 (int3, into) at privilege
// 3, as Linux's, so user code may raise them, any other int n faulting.
void idtFill(struct IdtGate idt[IDT_VECTORS], uintptr_t stubs);

// Moves vector's gate to the IST's stack ist, once that stack's top is in the TSS: a gate naming an empty slot
// would load RSP with 0.
void idtSetStack(struct IdtGate idt[IDT_VECTORS], unsigned vector, unsigned ist);

// Points vector's gate at handler, on the IST's stack ist, at privilege 0, in one 8-byte store, so an NMI never
// takes half a gate: the handler's top 32 bits must be the old one's, as the kernel's code lies in the top 2 GiB.
void idtSetGate(struct IdtGate idt[IDT_VECTORS], unsigned vector, uintptr_t handler, unsigned ist);

// The same, the gate's stack and privilege kept.
void idtMoveGate(struct IdtGate idt[IDT_VECTORS], unsigned vector, uintptr_t handler);

void idtLoad(const struct IdtGate idt[IDT_VECTORS]);

#endif
