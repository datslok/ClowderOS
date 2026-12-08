// Building and reading x86-64 page tables (arch/paging.h). The tables' own pages come through PageTableMemory, so the
// same code runs on the early allocator at boot, the buddy later, and a buffer in the Windows tests.
#pragma once

#include "mm/physical_range.h"

#include <stdint.h>

struct PageTableMemory {
    // A zeroed 4 KiB page for a table: 0 and its physical address, or -ENOMEM.
    int (*allocate)(void *context, uint64_t *physical);
    // Where the kernel reaches a table's physical page: the direct map, or the tests' buffer.
    void *(*reach)(void *context, uint64_t physical);
    // A table's page given back, once nothing reaches it and the TLB is flushed; nullptr where tables never go back
    // (the early allocator's).
    void (*free)(void *context, uint64_t physical);
    // Page-table isolation (docs/architecture/pti.md): a top-level table made as two zeroed pages, 8 KiB-aligned, as
    // Linux's, and given back. The first is the kernel's; the second, the user's, is loaded while the program runs.
    // Every user-half entry of the first is kept in the second too, so they share every table below; in the first it
    // is no-execute, as Linux's, so a program run on the kernel's table by a missed switch faults at once. nullptr,
    // both, for one page.
    int (*allocatePair)(void *context, uint64_t *physical);
    void (*freePair)(void *context, uint64_t physical);
    // Bits pageTableMap and pageTableMapRepeated leave out of every page they map: PAGE_GLOBAL in the kernel's tables
    // with page-table isolation, as a global TLB entry would outlive the switch to the program's table (Linux's
    // __default_kernel_pte_mask).
    uint64_t dropped;
    void *context;
};

// A new empty top-level table, or pair: 0 and its physical address, or -ENOMEM.
int pageTableCreate(const struct PageTableMemory *memory, uint64_t *root);

// Gives back what pageTableCreate made, the tables below it already gone; no core has it loaded.
void pageTableDestroy(const struct PageTableMemory *memory, uint64_t root);

// Maps [virtual, virtual + size) to [physical, physical + size) with the entry bits flags (PAGE_WRITE, PAGE_GLOBAL,
// PAGE_NO_EXECUTE, ...), each piece in the largest page up to largestPage (PAGE_SIZE, PAGE_SIZE_2M or PAGE_SIZE_1G)
// that both addresses' alignment and the size left allow. Leaves are marked accessed and dirty, so the CPU never
// writes them, as Linux's kernel mappings; tables are present and writable, so the leaf alone decides. 0; -EINVAL
// for addresses or a size not page-aligned, a range not canonical or wrapping, or a bad largestPage; -EEXIST over a
// page already mapped or kept (PAGE_NONE); -ENOMEM when a table cannot be had. On an error the pages mapped before it
// stay mapped.
int pageTableMap(const struct PageTableMemory *memory, uint64_t root, uint64_t virtual, uint64_t physical,
                 uint64_t size, uint64_t flags, uint64_t largestPage);

// Maps every page of [virtual, virtual + size) to the one 4 KiB page at physical, with flags, never PAGE_WRITE: one
// page seen at many addresses is for reading (the per-page array's gaps, mm/page_array.h). Whole aligned 2 MiB and
// 1 GiB pieces point to one shared table a level, made on first use, so any size costs at most two tables beyond the
// ones above them; entries pointing to one carry PAGE_SHARED_TABLE. Every entry of a shared table is present, so
// pageTableMap finds anything below one mapped (-EEXIST). 0;
// -EINVAL for addresses or a size not page-aligned, a range not canonical or wrapping, or flags as pageTableMap
// refuses them or with PAGE_WRITE; -EEXIST over anything mapped; -ENOMEM. On an error the pages mapped before it stay
// mapped. Shared tables must never be freed with one of the entries pointing to them.
int pageTableMapRepeated(const struct PageTableMemory *memory, uint64_t root, uint64_t virtual, uint64_t size,
                         uint64_t physical, uint64_t flags);

// Clears every page mapped in [virtual, virtual + size), 4 KiB and huge alike, skipping what is not mapped. The tables
// stay, as Linux's vunmap leaves them: the next mapping there reuses them, and they cost at most 1/512 of the most
// ever mapped. The TLB is the caller's to flush (mm/tlb.h). 0; -EINVAL for addresses or a size not page-aligned, a
// range not canonical or wrapping, a range cutting a huge page or reaching a shared table (a repeated range is never
// unmapped), and then nothing is cleared.
int pageTableUnmap(const struct PageTableMemory *memory, uint64_t root, uint64_t virtual, uint64_t size);

// Linux's change_page_attr_set_clr: the rights bits set (PAGE_WRITE, PAGE_NO_EXECUTE) on every page of
// [virtual, virtual + size), then those in clear cleared, the rest of each entry kept. The TLB is the caller's to
// flush (mm/tlb.h). 0; -EINVAL for any other bit, addresses or a size not page-aligned, a range not canonical or
// wrapping, cutting a huge page (Linux would split it; nothing asks that yet) or reaching a shared table; -EFAULT for a
// page not mapped. On an error nothing changed.
int pageTableChange(const struct PageTableMemory *memory, uint64_t root, uint64_t virtual, uint64_t size, uint64_t set,
                    uint64_t clear);

// Detaches the empty 4 KiB-page table under the 2 MiB entry for virtual, 2 MiB-aligned, so a huge page can go there:
// 0 and the table's physical address, its entry cleared; 0 and 0 when the entry is not present. The caller flushes
// the TLB, so no paging-structure cache still reaches the table, and only then frees it (Linux's
// pmd_free_pte_page). -EEXIST, and nothing changed, for a huge page there or a table with a page still mapped
// (Linux assumes it empty; checking costs 512 reads, only here); -EINVAL for virtual not aligned or not canonical.
int pageTableUnhookEmptyTable(const struct PageTableMemory *memory, uint64_t root, uint64_t virtual, uint64_t *table);

// Linux's preallocate_vmalloc_pages: a table under every top-level entry [virtual, virtual + size) touches, so the
// kernel half's top entries are all made before any address space copies them and never change after. 0; -EINVAL
// for addresses or a size not page-aligned, a range not canonical or wrapping; -ENOMEM.
int pageTablePrepareTop(const struct PageTableMemory *memory, uint64_t root, uint64_t virtual, uint64_t size);

// Linux's pgd_ctor: the kernel half's 256 top-level entries of from copied into to, so to shares every kernel table.
void pageTableCopyKernelHalf(const struct PageTableMemory *memory, uint64_t from, uint64_t to);

// The top-level entry for virtual, in the kernel half, copied from from to to, which then share the tables below it.
void pageTableShareTop(const struct PageTableMemory *memory, uint64_t from, uint64_t to, uint64_t virtual);

// The bytes of [virtual, virtual + size) that root maps, for a check: a step a page mapped and a hole at any level.
// UINT64_MAX for a range as pageTableUnmap refuses it.
uint64_t pageTableMapped(const struct PageTableMemory *memory, uint64_t root, uint64_t virtual, uint64_t size);

// A page of size bytes at physical leaving the page tables, for its owner to free.
typedef void PageLeafFree(void *context, uint64_t physical, uint64_t size);

// Linux's free_pgtables over the whole user half, its pages unmapped: each page mapped there handed to freeLeaf, every
// table below the root freed, the root's user entries cleared; the root and the kernel half stay. The TLB is the
// caller's: no core may have root loaded.
void pageTableFreeUserHalf(const struct PageTableMemory *memory, uint64_t root, PageLeafFree *freeLeaf, void *context);

// What leaves the tables in pageTableRelease, each after its entry is cleared: a page with the address it was mapped
// at; a table with an address in the range that it reaches, for a flush to name (INVPCID drops only that address's
// paging-structure cache entries, invlpg every one of its PCID).
// table nullptr keeps every table.
struct PageRelease {
    void (*page)(void *context, uint64_t virtual, uint64_t physical, uint64_t size);
    void (*table)(void *context, uint64_t virtual, uint64_t physical);
    void *context;
};

// Linux's unmap_page_range then free_pgtables, in the user half: each page of [start, end), kept ones (PAGE_NONE) too,
// cleared and handed over (a huge page only when the range covers it whole); each table below the root whose whole
// reach lies in [floor, ceiling), which no other region may use, emptied the same way and handed over after its
// entries. Nothing is freed here: the caller flushes the TLB first. Costs the entries visited: the range's, and the
// whole of each table freed. 0; -EINVAL, nothing changed, unless floor <= start < end <= ceiling <= USER_HALF_END, all
// page-aligned.
int pageTableRelease(const struct PageTableMemory *memory, uint64_t root, uint64_t start, uint64_t end, uint64_t floor,
                     uint64_t ceiling, const struct PageRelease *release);

// New rights for the user pages of a range.
struct PageProtection {
    // PAGE_WRITE and PAGE_NO_EXECUTE as wanted; or PAGE_NONE alone, each page kept but out of reach.
    uint64_t rights;
    // The pages never made writable: the zero page, and the kernel's own image (the vDSO's pages).
    uint64_t readOnlyPage;
    struct PhysicalRange readOnlyRange;
    // Each present entry changed, at virtual, for the caller to flush. One not present is in no TLB.
    void (*changed)(void *context, uint64_t virtual);
    void *context;
};

// Linux's change_protection, in the user half: each 4 KiB page of [start, end), present or kept (PAGE_NONE), given
// protection's rights, its memory type kept. Costs the entries of the tables there; a missing table is one step. 0;
// -EINVAL, nothing changed, unless start < end <= USER_HALF_END, page-aligned, and the rights are as above.
int pageTableProtect(const struct PageTableMemory *memory, uint64_t root, uint64_t start, uint64_t end,
                     const struct PageProtection *protection);

// The tables pageTableMove needs at to, made ahead so that it cannot fail. 0; -EINVAL, nothing changed, unless both
// ranges are page-aligned, not empty, in the user half and apart; -ENOMEM, the tables made staying.
int pageTablePrepareMove(const struct PageTableMemory *memory, uint64_t root, uint64_t from, uint64_t to,
                         uint64_t size);

// Linux's move_page_tables, in the user half: the entries of [from, from + size), pages kept by PAGE_NONE too, moved to
// [to, to + size), which holds no page, after pageTablePrepareMove of the same ranges with nothing changed at from
// since. Where both addresses are aligned to 2 MiB or 1 GiB, whole tables change places by one entry each; an empty one
// left at to ends up at from, where Linux warns and goes entry by entry. moved names each run of addresses, first page
// to last, to flush. Costs an entry a whole table, else the entries; a missing table is one step.
void pageTableMove(const struct PageTableMemory *memory, uint64_t root, uint64_t from, uint64_t to, uint64_t size,
                   void (*moved)(void *context, uint64_t first, uint64_t last), void *context);

// What one virtual address is mapped to: the physical address it reaches, the size of the page holding it, and the
// leaf entry's bits other than the address.
struct PageTranslation {
    uint64_t physical;
    uint64_t pageSize;
    uint64_t flags;
};

// 0 and the translation, or -EFAULT when the address is not mapped (a page kept by PAGE_NONE is not) or not
// canonical.
int pageTableTranslate(const struct PageTableMemory *memory, uint64_t root, uint64_t virtual,
                       struct PageTranslation *translation);
