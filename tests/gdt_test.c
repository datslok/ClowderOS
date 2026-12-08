#include <stddef.h>

#include "arch/gdt.h"
#include "test.h"

// Linux's GDT on x86-64 (arch/x86/kernel/cpu/common.c, gdt_page; desc_defs.h's DESC_CODE64 and friends), the
// values Asterinas writes out too (ostd/src/arch/x86/trap/gdt.rs): docs/research/INTERRUPTS.md.
static struct CpuTables tables;

TEST(theGdtHoldsLinuxsSegments) {
    cpuTablesInit(&tables, 0);
    CHECK_EQUAL(tables.gdt[0], 0ull);
    CHECK_EQUAL(tables.gdt[GDT_KERNEL32_CODE], 0x00cf9b000000ffffull);
    CHECK_EQUAL(tables.gdt[GDT_KERNEL_CODE], 0x00af9b000000ffffull);
    CHECK_EQUAL(tables.gdt[GDT_KERNEL_DATA], 0x00cf93000000ffffull);
    CHECK_EQUAL(tables.gdt[GDT_USER32_CODE], 0x00cffb000000ffffull);
    CHECK_EQUAL(tables.gdt[GDT_USER_DATA], 0x00cff3000000ffffull);
    CHECK_EQUAL(tables.gdt[GDT_USER_CODE], 0x00affb000000ffffull);
    CHECK_EQUAL(tables.gdt[7], 0ull);
}

// Linux's setup_getcpu (arch/x86/kernel/cpu/common.c): type 5, for user mode, 32-bit, in bytes; the limit the number.
TEST(theGdtsLastLimitIsTheCoresNumber) {
    cpuTablesInit(&tables, 0);
    CHECK_EQUAL(tables.gdt[15], 0x0040f50000000000ull);
    cpuTablesInit(&tables, 0x12345);
    CHECK_EQUAL(tables.gdt[15], 0x0041f50000002345ull);
}

// What user programs see in their registers, signal frames and ptrace: Linux's __USER_CS and friends.
TEST(theSelectorsAreLinuxs) {
    CHECK_EQUAL(SELECTOR_KERNEL_CODE, 0x10);
    CHECK_EQUAL(SELECTOR_KERNEL_DATA, 0x18);
    CHECK_EQUAL(SELECTOR_USER32_CODE, 0x23);
    CHECK_EQUAL(SELECTOR_USER_DATA, 0x2b);
    CHECK_EQUAL(SELECTOR_USER_CODE, 0x33);
    CHECK_EQUAL(SELECTOR_TSS, 0x40);
    CHECK_EQUAL(SELECTOR_CORE_NUMBER, 0x7b);
}

// The SDM's 64-bit TSS descriptor (figure 10-4): limit 15:0, base 23:0, type 9 present, base 31:24, then base 63:32.
TEST(theTssDescriptorSplitsItsBase) {
    uint64_t entries[2];
    gdtTssEntry(entries, 0xffffffff80123456, 0x67);
    CHECK_EQUAL(entries[0], 0x8000891234560067ull);
    CHECK_EQUAL(entries[1], 0xffffffffull);
}

TEST(theGdtPointsAtItsOwnTss) {
    cpuTablesInit(&tables, 0);
    uint64_t expected[2];
    gdtTssEntry(expected, (uintptr_t)&tables.tss, sizeof(tables.tss) - 1);
    CHECK_EQUAL(tables.gdt[GDT_TSS], expected[0]);
    CHECK_EQUAL(tables.gdt[GDT_TSS + 1], expected[1]);
}

// The SDM's 64-bit TSS (figure 10-11): 104 bytes, RSP0 at 4, IST1 at 36, the I/O map's base at 102.
TEST(theTssHasTheSdmsLayout) {
    CHECK_EQUAL(sizeof(struct Tss), (size_t)104);
    CHECK_EQUAL(offsetof(struct Tss, rsp), (size_t)4);
    CHECK_EQUAL(offsetof(struct Tss, ist), (size_t)36);
    CHECK_EQUAL(offsetof(struct Tss, ioMapBase), (size_t)102);
}

// Linux's IO_BITMAP_OFFSET_INVALID: the map's base past the TSS's limit, so user port I/O faults.
TEST(theIoMapLiesPastTheLimit) {
    cpuTablesInit(&tables, 0);
    CHECK_EQUAL(tables.tss.ioMapBase, (uint16_t)sizeof(struct Tss));
}
