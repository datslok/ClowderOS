#include "arch/page.h"
#include "arch/trampoline.h"
#include "test.h"

#include <string.h>

extern const unsigned char trampolineProtected[];
extern const unsigned char trampolineLong[];

static void entry(void *) {}

static const struct TrampolineCore CORES[2] = {{.apicId = 1}, {.apicId = 2}};

static constexpr uint64_t CODE = 0x9e000;
static constexpr uint64_t CR4_PCID = 1ull << 17;
static constexpr uint64_t CR4_PAE = 1ull << 5;
static constexpr uint64_t CR4_SMEP = 1ull << 20;
static constexpr uint64_t EFER_SYSCALL = 1ull << 0;
static constexpr uint64_t EFER_LONG_MODE = 1ull << 8;
static constexpr uint64_t EFER_LONG_MODE_ACTIVE = 1ull << 10;
static constexpr uint64_t EFER_NO_EXECUTE = 1ull << 11;

static struct TrampolineState state(void) {
    return (struct TrampolineState){
        .code = CODE,
        .pageTable = 0x7654000,
        .cr4 = CR4_PAE | CR4_SMEP | CR4_PCID,
        .efer = EFER_SYSCALL | EFER_LONG_MODE | EFER_LONG_MODE_ACTIVE | EFER_NO_EXECUTE,
        .pat = 0x0407050600070106,
        .entry = entry,
        .cores = CORES,
        .coreCount = 2,
        .x2apicIdLeaf = true,
    };
}

static struct TrampolineData filled(const struct TrampolineState *from) {
    struct TrampolineData data;
    memset(&data, 0xa5, sizeof(data));
    trampolineFillData(&data, from);
    return data;
}

// One page, which a STARTUP IPI names; it starts with Linux's cli and wbinvd.
TEST(theClimbFitsInOnePage) {
    CHECK(trampolineCodeSize() > 0);
    CHECK(trampolineCodeSize() <= PAGE_SIZE);
    CHECK_EQUAL(trampolineCode[0], 0xfa);
    CHECK_EQUAL(trampolineCode[1], 0x0f);
    CHECK_EQUAL(trampolineCode[2], 0x09);
}

// The far jumps land on the 32- and 64-bit parts at the code page's own address, through Linux's selectors.
TEST(theJumpsLandInTheCodePage) {
    struct TrampolineState from = state();
    struct TrampolineData data = filled(&from);
    CHECK_EQUAL(data.jump32.offset, (uint32_t)(CODE + (uint64_t)(trampolineProtected - trampolineCode)));
    CHECK_EQUAL(data.jump32.selector, 0x08);
    CHECK_EQUAL(data.jump64.offset, (uint32_t)(CODE + (uint64_t)(trampolineLong - trampolineCode)));
    CHECK_EQUAL(data.jump64.selector, 0x10);
    CHECK(data.jump32.offset > CODE);
    CHECK(data.jump64.offset > data.jump32.offset);
    CHECK(data.jump64.offset < CODE + trampolineCodeSize());
}

// Linux's tr_gdt in the data page, the register pointing at it; the IDT empty, so a fault shuts the core down.
TEST(theTablesAreLinuxs) {
    struct TrampolineState from = state();
    struct TrampolineData data = filled(&from);
    CHECK_EQUAL(data.gdt[0], 0ull);
    CHECK_EQUAL(data.gdt[1], 0x00cf9b000000ffffull);
    CHECK_EQUAL(data.gdt[2], 0x00af9b000000ffffull);
    CHECK_EQUAL(data.gdt[3], 0x00cf93000000ffffull);
    CHECK_EQUAL(data.gdtr.limit, 31);
    CHECK_EQUAL(data.gdtr.base, (uint32_t)(CODE + PAGE_SIZE + TRAMPOLINE_GDT));
    CHECK_EQUAL(data.idtr.limit, 0);
    CHECK_EQUAL(data.idtr.base, 0u);
}

// PCIDE off until CR3 holds a PCID table; LMA off, as some AMD CPUs fault on writing it; the rest the boot core's.
TEST(theRegistersAreTheBootCoresMasked) {
    struct TrampolineState from = state();
    struct TrampolineData data = filled(&from);
    CHECK_EQUAL(data.cr4, (uint32_t)(CR4_PAE | CR4_SMEP));
    CHECK_EQUAL(data.efer, EFER_SYSCALL | EFER_LONG_MODE | EFER_NO_EXECUTE);
    CHECK_EQUAL(data.pat, 0x0407050600070106ull);
    CHECK_EQUAL(data.cr3, 0x7654000u);
}

TEST(theKernelsSideIsPassedOn) {
    struct TrampolineState from = state();
    struct TrampolineData data = filled(&from);
    CHECK_EQUAL(data.entry, (uint64_t)(uintptr_t)entry);
    CHECK_EQUAL(data.cores, (uint64_t)(uintptr_t)CORES);
    CHECK_EQUAL(data.coreCount, 2u);
}

// The x2APIC ID from leaf 0xb where the CPU has it, else the 8-bit one from leaf 1.
TEST(theApicIdLeafFollowsTheCpu) {
    struct TrampolineState from = state();
    CHECK_EQUAL(filled(&from).cpuidLeaf, 0xbu);
    from.x2apicIdLeaf = false;
    CHECK_EQUAL(filled(&from).cpuidLeaf, 1u);
}
