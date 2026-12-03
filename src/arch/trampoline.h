// The climb from real mode to the kernel, as Linux's trampoline_64.S (docs/research/TRAMPOLINE.md): the code, copied
// to the page a STARTUP IPI names, and the data page after it, which says everything that depends on an address, so
// the code needs no relocation. A core finds its own stack by its APIC ID, so all can climb at once, with no stack
// and no lock: the boot core already checked the CPU, so there is no verify_cpu to call.
#pragma once

// The data page's fields, by offset; the assembly reads them (struct TrampolineData, checked below).
#define TRAMPOLINE_ENTRY 0
#define TRAMPOLINE_EFER 8
#define TRAMPOLINE_PAT 16
#define TRAMPOLINE_CORES 24
#define TRAMPOLINE_CR4 32
#define TRAMPOLINE_CR3 36
#define TRAMPOLINE_CORE_COUNT 40
#define TRAMPOLINE_CPUID_LEAF 44
#define TRAMPOLINE_JUMP32 48
#define TRAMPOLINE_JUMP64 56
#define TRAMPOLINE_GDTR 64
#define TRAMPOLINE_IDTR 72
#define TRAMPOLINE_GDT 80
// The data page follows the code page.
#define TRAMPOLINE_DATA_OFFSET 0x1000

// One core's line in the list the climb searches (struct TrampolineCore).
#define TRAMPOLINE_CORE_APIC_ID 0
#define TRAMPOLINE_CORE_STACK_TOP 8
#define TRAMPOLINE_CORE_ARGUMENT 16
#define TRAMPOLINE_CORE_SIZE 24

// Linux's CR0_STATE (PE, MP, ET, NE, WP, AM, PG), the climb's CR0 with paging and before it.
#define TRAMPOLINE_CR0 0x80050033
#define TRAMPOLINE_CR0_NO_PAGING 0x00050033

// The selectors of the climb's GDT: Linux's tr_gdt, the same as the kernel's (arch/gdt.h).
#define TRAMPOLINE_CODE32 0x08
#define TRAMPOLINE_CODE64 0x10
#define TRAMPOLINE_DATA32 0x18

#ifndef __ASSEMBLER__

#include <stddef.h>
#include <stdint.h>

// A core the climb may find: its APIC ID, and the stack and argument it calls the entry with.
struct TrampolineCore {
    uint32_t apicId;
    uint64_t stackTop;
    uint64_t argument;
};
static_assert(offsetof(struct TrampolineCore, apicId) == TRAMPOLINE_CORE_APIC_ID);
static_assert(offsetof(struct TrampolineCore, stackTop) == TRAMPOLINE_CORE_STACK_TOP);
static_assert(offsetof(struct TrampolineCore, argument) == TRAMPOLINE_CORE_ARGUMENT);
static_assert(sizeof(struct TrampolineCore) == TRAMPOLINE_CORE_SIZE);

// A far pointer for an indirect far jump: the 32-bit offset, then the selector.
struct [[gnu::packed]] TrampolineJump {
    uint32_t offset;
    uint16_t selector;
};

// A descriptor table's register: limit, then a 32-bit base, as lgdtl and lidtl read it.
struct [[gnu::packed]] TrampolineTableRegister {
    uint16_t limit;
    uint32_t base;
};

struct TrampolineData {
    // The kernel's function the core calls on its own stack, with its argument: entry(argument). It never returns.
    uint64_t entry;
    // The boot core's EFER without LMA ("Some AMD processors will #GP(0) if EFER.LMA is set in WRMSR", Linux's
    // trampoline header), and Linux's PAT layout, which the kernel's entries use.
    uint64_t efer;
    uint64_t pat;
    // The cores to find, struct TrampolineCore, a kernel address: read through the table's kernel half.
    uint64_t cores;
    // The boot core's CR4 without PCIDE, which the climb cannot have before CR3 is a PCID table; and the trampoline's
    // table, below 4 GiB.
    uint32_t cr4;
    uint32_t cr3;
    uint32_t coreCount;
    // Which CPUID leaf names the core's APIC ID: 0xb (EDX, the x2APIC ID) or 1 (EBX's top byte).
    uint32_t cpuidLeaf;
    alignas(8) struct TrampolineJump jump32;
    alignas(8) struct TrampolineJump jump64;
    alignas(8) struct TrampolineTableRegister gdtr;
    // All zeros: a fault during the climb shuts the core down, as Linux's tr_idt.
    alignas(8) struct TrampolineTableRegister idtr;
    uint64_t gdt[4];
};
static_assert(offsetof(struct TrampolineData, entry) == TRAMPOLINE_ENTRY);
static_assert(offsetof(struct TrampolineData, efer) == TRAMPOLINE_EFER);
static_assert(offsetof(struct TrampolineData, pat) == TRAMPOLINE_PAT);
static_assert(offsetof(struct TrampolineData, cores) == TRAMPOLINE_CORES);
static_assert(offsetof(struct TrampolineData, cr4) == TRAMPOLINE_CR4);
static_assert(offsetof(struct TrampolineData, cr3) == TRAMPOLINE_CR3);
static_assert(offsetof(struct TrampolineData, coreCount) == TRAMPOLINE_CORE_COUNT);
static_assert(offsetof(struct TrampolineData, cpuidLeaf) == TRAMPOLINE_CPUID_LEAF);
static_assert(offsetof(struct TrampolineData, jump32) == TRAMPOLINE_JUMP32);
static_assert(offsetof(struct TrampolineData, jump64) == TRAMPOLINE_JUMP64);
static_assert(offsetof(struct TrampolineData, gdtr) == TRAMPOLINE_GDTR);
static_assert(offsetof(struct TrampolineData, idtr) == TRAMPOLINE_IDTR);
static_assert(offsetof(struct TrampolineData, gdt) == TRAMPOLINE_GDT);

// What the data says, from the boot core and the kernel.
struct TrampolineState {
    // The code page, physical; the data page follows it.
    uint64_t code;
    // The trampoline's top table, physical, below 4 GiB.
    uint32_t pageTable;
    // The boot core's CR4 and EFER as read, and the PAT layout to load.
    uint64_t cr4;
    uint64_t efer;
    uint64_t pat;
    void (*entry)(void *argument);
    const struct TrampolineCore *cores;
    uint32_t coreCount;
    // The boot core's CPUID has leaf 0xb with a non-zero EBX: the x2APIC ID is there.
    bool x2apicIdLeaf;
};

// The climb's code, to copy to the code page; it fits in one page.
extern const unsigned char trampolineCode[];
size_t trampolineCodeSize(void);

// The data page filled from state: the far jumps and the GDT's base at the code page's address, Linux's GDT, an empty
// IDT, the registers masked as the climb needs them.
void trampolineFillData(struct TrampolineData *data, const struct TrampolineState *state);

#endif
