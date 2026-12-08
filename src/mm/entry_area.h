// The doorway into the kernel under page-table isolation (docs/architecture/pti.md), Linux's cpu_entry_area: all a
// program's own table holds of the kernel. Most of it lies in one top-level slot that the kernel's table and the
// programs' share: the IDT, then each core's entry stack, GDT and TSS, and IST stacks, second mappings of pages the
// kernel keeps elsewhere, so sgdt and sidt tell a program nothing of where those are. These are global pages, the same
// in both tables. The rest keeps its own address: the entry code, and each core's page of tables, which the syscall
// entry reaches through GS. Those are not global: the kernel's table may hold them in a huge page, and a CPU whose TLB
// holds both sizes for one address may raise a machine check.
#pragma once

#include "arch/page.h"
#include "mm/page_table.h"

#include <stddef.h>
#include <stdint.h>

// The top-level slot below the kernel's image, where KASLR's regions end (mm/layout.h).
static constexpr uint64_t ENTRY_AREA_START = 0xffffff0000000000;
static constexpr uint64_t ENTRY_AREA_SIZE = 1ull << 39;

// #DF, NMI, #DB, #MC.
static constexpr size_t ENTRY_AREA_IST_STACKS = 4;
static constexpr uint64_t ENTRY_AREA_IST_PAGES = 2;

// A core's area in pages: a guard, the entry stack, the tables; then each IST stack above a guard of its own. The next
// area's guard, or nothing, follows.
static constexpr uint64_t ENTRY_AREA_STACK_PAGE = 1;
static constexpr uint64_t ENTRY_AREA_TABLES_PAGE = 2;
static constexpr uint64_t ENTRY_AREA_IST_PAGE = 4;
static constexpr uint64_t ENTRY_AREA_IST_STRIDE = ENTRY_AREA_IST_PAGES + 1;
static constexpr uint64_t ENTRY_AREA_CORE_PAGES =
    ENTRY_AREA_IST_PAGE + ENTRY_AREA_IST_STACKS * ENTRY_AREA_IST_STRIDE - 1;
// What a core adds to a program's table: its entry stack, its IST stacks, its tables twice.
static constexpr uint64_t ENTRY_AREA_CORE_MAPPED = 3 + ENTRY_AREA_IST_STACKS * ENTRY_AREA_IST_PAGES;

static inline uint64_t entryAreaTables(uint64_t start) {
    return start + ENTRY_AREA_TABLES_PAGE * PAGE_SIZE;
}

// IST stack index's bottom in the area at start.
static inline uint64_t entryAreaIstStack(uint64_t start, size_t index) {
    return start + (ENTRY_AREA_IST_PAGE + index * ENTRY_AREA_IST_STRIDE) * PAGE_SIZE;
}

struct EntryAreas {
    // Dropping nothing (mm/page_table.h), so the area's pages are global.
    const struct PageTableMemory *tables;
    uint64_t kernelRoot;
    // The cores that may be added.
    unsigned cores;
    // A whole number below bound, every one as likely; nullptr with nokaslr, each area then in its core's place.
    uint32_t (*pick)(void *context, uint32_t bound);
    void *context;
    // entryAreasStart's: the table whose kernel half every program's own table copies.
    uint64_t userRoot;
    // The cores added, for the boot's check.
    unsigned added;
};

// A core's pages, by the addresses the kernel's table maps them at.
struct EntryAreaCore {
    unsigned number;
    // struct CpuTables, a page of its own; the entry stack, one page; the IST stacks' bottoms.
    uintptr_t tables;
    uintptr_t entryStack;
    uintptr_t istStacks[ENTRY_AREA_IST_STACKS];
};

// The slot's top-level entry made in the kernel's table and shared with a new userRoot. 0, or -ENOMEM.
int entryAreasStart(struct EntryAreas *areas);

// [virtual, virtual + size) of the kernel's table in userRoot too, at the same address, 4 KiB pages with flags. Like
// entryAreasAddCore, before the first address space is made: it may add a top-level entry, which spaces copy. 0;
// -EFAULT for a page the kernel does not map; pageTableMap's errors.
int entryAreasShare(const struct EntryAreas *areas, uintptr_t virtual, uint64_t size, uint64_t flags);

// The IDT's page, read-only at the slot's start. 0 or an error as entryAreasShare's.
int entryAreasAddIdt(const struct EntryAreas *areas, uintptr_t idt);

// The core's area, at a random place in the core's share of the slot (Linux's init_cea_offsets draws until no two are
// the same), and its tables' page where GS reaches it. 0 and the area's address; -EINVAL for a core past cores; an
// error as entryAreasShare's, with nothing left mapped.
int entryAreasAddCore(struct EntryAreas *areas, const struct EntryAreaCore *core, uint64_t *start);

// The kernel's own, named once when this boot isolates; nullptr before and otherwise.
void entryAreasUse(struct EntryAreas *areas);
struct EntryAreas *entryAreasKernel(void);
