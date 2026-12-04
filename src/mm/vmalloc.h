// vmalloc: memory contiguous in the vmalloc area made of pages from the buddy that need not be, as Linux's
// (docs/research/VMALLOC.md). Every whole 2 MiB piece is a 2 MiB block mapped as one huge page, fewer TLB misses for
// big buffers, and what is left 4 KiB pages; if a 2 MiB block cannot be had, the whole buffer is made again of 4 KiB
// pages, as Linux's fallback. Linux maps huge only for callers who ask (VM_ALLOW_HUGE_VMAP), as some of its code walks
// the tables expecting small pages; nothing of ours does.
//
// vfree unmaps and leaves the buffer waiting in the area (mm/vmalloc_area.h); its pages and addresses go back only
// after the purge's flush on every core, as Managarm: nothing can reach a page through an old TLB entry once the buddy
// hands it to someone else. Linux gives the pages back before its flush, and only the addresses wait. A request costs
// a page list of 8 bytes a block; nothing runs when idle.
#pragma once

#include "mm/buddy.h"
#include "mm/page_table.h"
#include "mm/tlb.h"
#include "mm/vmalloc_area.h"

#include <stddef.h>
#include <stdint.h>

// The blocks of one buffer, Linux's vm_struct pages: each entry a block's physical address, its order (0 or 9) in the
// low bits, which are zero in an address of whole pages.
struct VmallocPages {
    uint64_t count;
    uint64_t blocks[];
};

struct Vmalloc {
    struct VmallocArea *area;
    struct Buddy *buddy;
    // The kernel's tables and where their pages come from, given back too: a huge page replaces an empty table. The
    // TLB's flush is the area's.
    const struct PageTableMemory *tables;
    uint64_t root;
    // A page list of bytes, nullptr when memory runs out, and back: kmalloc in the kernel.
    void *(*allocateList)(void *context, size_t bytes);
    void (*freeList)(void *context, void *list);
    // Told of a vfree of anything vmalloc did not hand out, which then frees nothing: the kernel panics.
    void (*badFree)(void *context, const void *address);
    void *context;
};

// size bytes, rounded up to pages, writable, never executable, global; a guard page after them. Zeroed when zero says
// so or the buddy zeroes everything. nullptr for a size of 0 or when memory, addresses or tables run out, with
// everything taken given back.
void *vmallocAllocate(const struct Vmalloc *vmalloc, size_t size, bool zero);

// Unmaps what vmallocAllocate handed out at address and leaves it waiting for the area's purge, which flushes and
// then gives back its pages and range; past the area's most waiting, the purge comes at once. Allocates nothing.
// nullptr is ignored, as Linux's; anything else goes to badFree.
void vmallocFree(const struct Vmalloc *vmalloc, const void *address);

// A waiting buffer's pages and page list back, its owner record from the area: the area's giveBack for
// VMALLOC_USE_PAGES. Returns the pages given back.
uint64_t vmallocGiveBack(const struct Vmalloc *vmalloc, void *owner);

// The kernel's, Linux's names, on the one vmallocUse names: nullptr from vmalloc before it is named.
void vmallocUse(const struct Vmalloc *vmalloc);
void *vmalloc(size_t size);
void *vzalloc(size_t size);
void vfree(const void *address);
