#include "arch/trampoline.h"

#include "arch/page.h"
#include "lib/memory.h"

extern const unsigned char trampolineProtected[];
extern const unsigned char trampolineLong[];
extern const unsigned char trampolineCodeEnd[];

static constexpr uint64_t CR4_PCID = 1ull << 17;
static constexpr uint64_t EFER_LONG_MODE_ACTIVE = 1ull << 10;

// Linux's tr_gdt: 32-bit code, 64-bit code, data, each flat 4 GiB.
static const uint64_t GDT[] = {0, 0x00cf9b000000ffff, 0x00af9b000000ffff, 0x00cf93000000ffff};
static_assert(sizeof(GDT) == sizeof(((struct TrampolineData *)nullptr)->gdt));

size_t trampolineCodeSize(void) {
    return (size_t)(trampolineCodeEnd - trampolineCode);
}

static uint32_t at(const struct TrampolineState *state, const unsigned char *label) {
    return (uint32_t)(state->code + (uint64_t)(label - trampolineCode));
}

void trampolineFillData(struct TrampolineData *data, const struct TrampolineState *state) {
    uint64_t dataPage = state->code + PAGE_SIZE;
    *data = (struct TrampolineData){
        .entry = (uint64_t)(uintptr_t)state->entry,
        .efer = state->efer & ~EFER_LONG_MODE_ACTIVE,
        .pat = state->pat,
        .cores = (uint64_t)(uintptr_t)state->cores,
        .cr4 = (uint32_t)(state->cr4 & ~CR4_PCID),
        .cr3 = state->pageTable,
        .coreCount = state->coreCount,
        .cpuidLeaf = state->x2apicIdLeaf ? 0xb : 1,
        .jump32 = {.offset = at(state, trampolineProtected), .selector = TRAMPOLINE_CODE32},
        .jump64 = {.offset = at(state, trampolineLong), .selector = TRAMPOLINE_CODE64},
        .gdtr = {.limit = sizeof(GDT) - 1, .base = (uint32_t)(dataPage + TRAMPOLINE_GDT)},
    };
    memcpy(data->gdt, GDT, sizeof(GDT));
}
