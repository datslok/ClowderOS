// PCID: TLB entries kept by a number in CR3's low bits, so loading another address space need not flush them
// (docs/architecture/pcid.md). Linux's scheme (arch/x86/mm/tlb.c): each core remembers the last few spaces it ran, a
// slot each, and how far each slot's entries follow the space's changes (its generation). A slot's number is its index
// plus 1; with page-table isolation the program's table has that plus 2048. The same code runs without PCID, with no
// numbers and a flush at every load. The instructions come through PcidCpu, so the tests run it on a pretend TLB. Read
// by the entries' assembly too, so its C parts are hidden from the assembler.
#pragma once

// CR3's bits: 12 picks the second table of a pair, the program's (mm/page_table.h), as Linux's PTI_USER_PGTABLE_BIT;
// 11 the program's number, as its PTI_USER_PCID_BIT; 63, on a write, keeps the number's TLB entries.
#define CR3_USER_TABLE_BIT 12
#define CR3_USER_TABLE (1 << CR3_USER_TABLE_BIT)
#define CR3_USER_NUMBER (1 << 11)
#define CR3_KEEP_TLB_BIT 63
// struct PcidCore's two words for the way out to user mode.
#define PCID_CORE_USER_TABLE 0
#define PCID_CORE_USER_FLUSH 8

#ifndef __ASSEMBLER__

#include "arch/page.h"
#include "arch/per_core.h"

#include <stddef.h>
#include <stdint.h>

static constexpr uint64_t CR3_KEEP_TLB = 1ull << CR3_KEEP_TLB_BIT;

// Linux's TLB_NR_DYN_ASIDS.
static constexpr unsigned PCID_SLOTS = 6;

// The kernel's own tables' space ID, as Linux's init_mm's: never a program's space's (theirs count up from 1), so a
// slot taken over for them is flushed, not kept with the old space's entries, as an unused slot's 0 would be.
static constexpr uint64_t PCID_KERNEL_TABLES = UINT64_MAX;

// What the CPU has, the same on every core, and its instructions.
struct PcidCpu {
    bool pcid;
    // INVPCID: a page flushed from another number than the loaded one.
    bool invpcid;
    // Page-table isolation: a second number a slot, and no global pages of the kernel's.
    bool isolated;
    void (*writeCr3)(void *context, uint64_t value);
    // invlpg: the page's entries of the loaded number, and global ones.
    void (*invalidatePage)(void *context, uint64_t virtual);
    // invpcid: the page's entries of number.
    void (*invalidatePageOf)(void *context, uint64_t number, uint64_t virtual);
    void *context;
};

struct PcidSlot {
    // The space whose entries the slot's numbers hold, 0 for none: never used again by another, unlike its address.
    uint64_t spaceId;
    // The space's tlbGeneration those entries follow (Linux's tlb_gen).
    uint64_t generation;
    // The program's number is to be flushed before it is next used; for the loaded slot PcidCore's userFlush says so.
    bool userStale;
};

// A core's, Linux's cpu_tlbstate.
struct PcidCore {
    // With isolation: what CR3 takes on the way to user mode, and CR3_KEEP_TLB to turn that bit off there, once, so the
    // write flushes (Linux's user_pcid_flush_mask, here without a branch or a read of CR3 in the exit).
    uint64_t userTable;
    uint64_t userFlush;
    // The loaded space's CR3, whose write flushes its number.
    uint64_t kernelTable;
    struct PcidSlot slots[PCID_SLOTS];
    unsigned loaded;
    // The slot next taken over, in turn.
    unsigned next;
    // A kernel page changed while not global, so every other slot's number may hold its old entry (Linux's
    // invalidate_other).
    bool othersStale;
};
static_assert(offsetof(struct PcidCore, userTable) == PCID_CORE_USER_TABLE);
static_assert(offsetof(struct PcidCore, userFlush) == PCID_CORE_USER_FLUSH);

// A change of a space's entries, made and its generation raised to generation.
struct PcidChange {
    uint64_t spaceId;
    uint64_t generation;
    uint64_t start;
    // 0 for the whole space.
    uint64_t pages;
};

// The kernel's, filled by the boot before another core starts, and each core's, read by the entries through GS.
extern struct PcidCpu pcidCpu;
PER_CORE extern struct PcidCore pcidCore;

// Linux's choose_new_asid and load_new_mm_cr3: the space loaded, its TLB entries kept if its slot has them up to
// generation, read from the space before. Loaded and up to date already, nothing is written. Interrupts off.
void pcidLoad(const struct PcidCpu *cpu, struct PcidCore *core, uint64_t root, uint64_t spaceId, uint64_t generation);

// Linux's flush_tlb_func: the change's entries flushed from this core if it has the space loaded; if not, the next load
// sees the generation. A single change is flushed by its pages; with one missed before it, the whole space. Preemption
// off, the core the one running.
void pcidFlush(const struct PcidCpu *cpu, struct PcidCore *core, const struct PcidChange *change);

// Linux's flush_tlb_one_kernel: a page of the kernel's flushed from this core. Preemption off.
void pcidFlushKernelPage(const struct PcidCpu *cpu, struct PcidCore *core, uint64_t virtual);

#endif
