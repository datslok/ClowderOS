#include "arch/gdt.h"

#include <stddef.h>

PER_CORE struct CpuTables coreTables;

// Linux's descriptor flags (arch/x86/include/asm/desc_defs.h): the access byte in the low 8 bits, the granularity,
// size and long-mode bits at 12-15. Segments are marked accessed already, so the CPU never writes to the GDT.
enum : uint16_t {
    DESCRIPTOR_ACCESSED = 0x0001,
    DESCRIPTOR_READ_WRITE = 0x0002,
    DESCRIPTOR_EXPAND_DOWN = 0x0004,
    DESCRIPTOR_CODE = 0x0008,
    DESCRIPTOR_SEGMENT = 0x0010,
    DESCRIPTOR_USER = 3 << 5,
    DESCRIPTOR_PRESENT = 0x0080,
    DESCRIPTOR_LONG_CODE = 0x2000,
    DESCRIPTOR_32_BIT = 0x4000,
    DESCRIPTOR_4K_GRANULARITY = 0x8000,
    DESCRIPTOR_TSS_AVAILABLE = 0x0009,
};

static constexpr uint16_t DATA = DESCRIPTOR_SEGMENT | DESCRIPTOR_PRESENT | DESCRIPTOR_ACCESSED | DESCRIPTOR_READ_WRITE;
static constexpr uint16_t CODE = DATA | DESCRIPTOR_CODE;
static constexpr uint16_t CODE32 = CODE | DESCRIPTOR_4K_GRANULARITY | DESCRIPTOR_32_BIT;
static constexpr uint16_t CODE64 = CODE | DESCRIPTOR_4K_GRANULARITY | DESCRIPTOR_LONG_CODE;
static constexpr uint16_t DATA64 = DATA | DESCRIPTOR_4K_GRANULARITY | DESCRIPTOR_32_BIT;

// Linux's setup_getcpu: read-only data, which a program may name but a 64-bit one has no use for.
static constexpr uint16_t CORE_NUMBER = DESCRIPTOR_SEGMENT | DESCRIPTOR_PRESENT | DESCRIPTOR_ACCESSED |
                                        DESCRIPTOR_EXPAND_DOWN | DESCRIPTOR_32_BIT | DESCRIPTOR_USER;

// Long mode ignores a segment's base and limit; Linux gives each the whole 4 GiB all the same.
static constexpr uint32_t WHOLE_LIMIT = 0xfffff;

// Linux's GDT_ENTRY_INIT: an 8-byte descriptor from its flags, base and limit, each split across the entry as the
// 286's layout left them.
static uint64_t gdtEntry(uint16_t flags, uint32_t base, uint32_t limit) {
    return (uint64_t)(limit & 0xffff) | (uint64_t)(base & 0xffffff) << 16 | (uint64_t)(flags & 0xff) << 40 |
           (uint64_t)(limit >> 16 & 0xf) << 48 | (uint64_t)(flags >> 12 & 0xf) << 52 | (uint64_t)(base >> 24) << 56;
}

void gdtTssEntry(uint64_t entries[2], uint64_t base, uint32_t limit) {
    entries[0] = gdtEntry(DESCRIPTOR_TSS_AVAILABLE | DESCRIPTOR_PRESENT, (uint32_t)base, limit);
    entries[1] = base >> 32;
}

void cpuTablesInit(struct CpuTables *tables, unsigned core) {
    *tables = (struct CpuTables){};
    tables->gdt[GDT_KERNEL32_CODE] = gdtEntry(CODE32, 0, WHOLE_LIMIT);
    tables->gdt[GDT_KERNEL_CODE] = gdtEntry(CODE64, 0, WHOLE_LIMIT);
    tables->gdt[GDT_KERNEL_DATA] = gdtEntry(DATA64, 0, WHOLE_LIMIT);
    tables->gdt[GDT_USER32_CODE] = gdtEntry(CODE32 | DESCRIPTOR_USER, 0, WHOLE_LIMIT);
    tables->gdt[GDT_USER_DATA] = gdtEntry(DATA64 | DESCRIPTOR_USER, 0, WHOLE_LIMIT);
    tables->gdt[GDT_USER_CODE] = gdtEntry(CODE64 | DESCRIPTOR_USER, 0, WHOLE_LIMIT);
    tables->gdt[GDT_CORE_NUMBER] = gdtEntry(CORE_NUMBER, 0, core);
    tables->tss.ioMapBase = sizeof(tables->tss);
    gdtTssEntry(&tables->gdt[GDT_TSS], (uintptr_t)&tables->tss, sizeof(tables->tss) - 1);
}

static void loadTss(void) {
    __asm__ volatile("ltr %0" : : "r"(SELECTOR_TSS) : "memory");
}

void cpuTablesLoad(struct CpuTables *tables) {
    struct TableRegister gdt = {.limit = sizeof(tables->gdt) - 1, .base = (uintptr_t)tables->gdt};
    // CS cannot be moved to: a far return pops the new CS with the address to go on at.
    __asm__ volatile("lgdt %0\n\t" "pushq %1\n\t" "leaq 1f(%%rip), %%rax\n\t" "pushq %%rax\n\t" "lretq\n" "1:"
                     :
                     : "m"(gdt), "i"(SELECTOR_KERNEL_CODE)
                     : "rax", "memory");
    __asm__ volatile("mov %0, %%ss" : : "r"((uint32_t)SELECTOR_KERNEL_DATA));
    __asm__ volatile("mov %0, %%ds\n\t" "mov %0, %%es\n\t" "mov %0, %%fs\n\t" "mov %0, %%gs" : : "r"(0u));
    loadTss();
}

void cpuTablesUseAt(struct CpuTables *tables, uintptr_t address) {
    // Written again, so available: a busy TSS's load faults.
    gdtTssEntry(&tables->gdt[GDT_TSS], address + offsetof(struct CpuTables, tss), sizeof(tables->tss) - 1);
    loadTss();
    struct TableRegister gdt = {.limit = sizeof(tables->gdt) - 1, .base = address + offsetof(struct CpuTables, gdt)};
    __asm__ volatile("lgdt %0" : : "m"(gdt) : "memory");
}
