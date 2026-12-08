// A core's GDT and TSS (docs/research/INTERRUPTS.md). Linux's layout to the entry, so user programs see Linux's
// selectors (0x33, 0x2b, 0x23) in their registers, signal frames and ptrace; the order is SYSRET's: user data between
// the 32- and 64-bit user code. The TSS holds the IST stacks' tops and, with user mode, RSP0.
#pragma once

#include "arch/page.h"
#include "arch/per_core.h"

#include <stdint.h>

// Linux's GDT_ENTRY_* (arch/x86/include/asm/segment.h); the TSS takes two entries. 10-14 (LDT, TLS) are Linux's too,
// left empty until their system calls come. 15 is no segment to use: its limit is the core's number, which a program
// reads by LSL (vdso/getcpu.S). Linux's has the memory node above bit 12; ours is 0, so every number fits.
enum : uint8_t {
    GDT_KERNEL32_CODE = 1,
    GDT_KERNEL_CODE = 2,
    GDT_KERNEL_DATA = 3,
    GDT_USER32_CODE = 4,
    GDT_USER_DATA = 5,
    GDT_USER_CODE = 6,
    GDT_TSS = 8,
    GDT_CORE_NUMBER = 15,
    GDT_ENTRIES = 16,
};

// A selector is an entry's index times 8, with the privilege level in its low bits: 3 for user segments.
static constexpr uint16_t SELECTOR_KERNEL_CODE = GDT_KERNEL_CODE * 8;
static constexpr uint16_t SELECTOR_KERNEL_DATA = GDT_KERNEL_DATA * 8;
static constexpr uint16_t SELECTOR_USER32_CODE = GDT_USER32_CODE * 8 + 3;
static constexpr uint16_t SELECTOR_USER_DATA = GDT_USER_DATA * 8 + 3;
static constexpr uint16_t SELECTOR_USER_CODE = GDT_USER_CODE * 8 + 3;
static constexpr uint16_t SELECTOR_TSS = GDT_TSS * 8;
static constexpr uint16_t SELECTOR_CORE_NUMBER = GDT_CORE_NUMBER * 8 + 3;

// The IST's seven stacks; a gate names one by its index plus 1 (0 means no switch).
static constexpr unsigned TSS_IST_COUNT = 7;

// The SDM's 64-bit TSS (figure 10-11), Linux's struct x86_hw_tss.
struct [[gnu::packed]] Tss {
    uint32_t reserved1;
    // The stacks for privilege levels 0-2; RSP0 is the kernel's when user code is interrupted.
    uint64_t rsp[3];
    uint64_t reserved2;
    uint64_t ist[TSS_IST_COUNT];
    uint32_t reserved3;
    uint32_t reserved4;
    uint16_t reserved5;
    uint16_t ioMapBase;
};
static_assert(sizeof(struct Tss) == 104);

// One core's tables, a page with nothing else in it: page-table isolation maps it in programs' tables
// (mm/entry_area.h). So the TSS never crosses a page either, as Linux asserts (its errata, the SDM's advice).
struct CpuTables {
    alignas(PAGE_SIZE) uint64_t gdt[GDT_ENTRIES];
    struct Tss tss;
};
static_assert(sizeof(struct CpuTables) == PAGE_SIZE);

// Each core's, in its own per-core copy, as Linux's gdt_page and cpu_tss_rw.
PER_CORE extern struct CpuTables coreTables;

// What lgdt and lidt read: a table's limit (its size less 1) and its address.
struct [[gnu::packed]] TableRegister {
    uint16_t limit;
    uint64_t base;
};

// The two entries of a 64-bit TSS descriptor, type 9 (available), present.
void gdtTssEntry(uint64_t entries[2], uint64_t base, uint32_t limit);

// Linux's segments, core's number in the last, a TSS with no stacks yet and its I/O map past its limit, so user port
// I/O faults.
void cpuTablesInit(struct CpuTables *tables, unsigned core);

// The running core's number as a program reads it from the GDT.
static inline uint32_t gdtCoreNumber(void) {
    uint32_t limit;
    __asm__ volatile("lsl %1, %0" : "=r"(limit) : "r"((uint32_t)SELECTOR_CORE_NUMBER) : "cc");
    return limit;
}

// Loads the GDT, reloads CS by a far return, SS with the kernel's data and DS, ES, FS, GS with null (as Linux's
// "DS: 0000 ES: 0000"), then the TSS. Once per tables: the TSS's load marks it busy, and a second load faults.
void cpuTablesLoad(struct CpuTables *tables);

// Page-table isolation: the loaded tables used from now on through address, their second, read-only mapping
// (mm/entry_area.h), so sgdt tells a program nothing. The GDT last, as the TSS's load writes to it.
void cpuTablesUseAt(struct CpuTables *tables, uintptr_t address);
