// An address space: the page tables a process's code runs in, the kernel's half shared with every other
// (docs/research/USER_MODE.md), the page-table part of Linux's mm_struct. Its top-level table copies the kernel's 256
// upper entries, which never change after boot (pageTablePrepareTop), so the copy never goes stale. A core keeps the
// one it last loaded while kernel threads run (the scheduler's lazy switch), holding a reference, so a space is freed
// only once no thread uses it and no core has it loaded. Pure: tables, pages and the struct come through the caller's
// hooks, so the Windows tests run it on a buffer.
#pragma once

#include "lib/refcount.h"
#include "mm/page_table.h"

#include <stdint.h>

struct AddressSpace;

struct AddressSpaceMemory {
    // The space's own tables; the kernel's top-level table, whose upper half each space copies.
    const struct PageTableMemory *tables;
    uint64_t kernelRoot;
    // User memory, a zeroed 4 KiB page at a time, as tables are: user code never sees what a page held before.
    const struct PageTableMemory *pages;
    // A zeroed struct, nullptr when memory runs out; given back once the space is freed.
    struct AddressSpace *(*allocate)(void *context);
    void (*free)(void *context, struct AddressSpace *space);
    // A reference count misused, now saturated (lib/refcount.h), problem in Linux's words: the kernel warns.
    void (*referenceBroken)(void *context, struct AddressSpace *space, const char *problem);
    void *context;
};

struct AddressSpace {
    // The top-level table's physical address, what CR3 takes.
    uint64_t root;
    // Linux's mm_count: each thread in it and each core with it loaded.
    struct Refcount references;
    const struct AddressSpaceMemory *memory;
};

// A new space holding one reference, the kernel half shared, no user page: 0, or -ENOMEM.
int addressSpaceCreate(const struct AddressSpaceMemory *memory, struct AddressSpace **space);

// Zeroed pages mapped at [virtual, virtual + size) for user code, with rights PAGE_WRITE and PAGE_NO_EXECUTE as
// asked; 4 KiB pages. 0; -EINVAL for addresses or a size not page-aligned, a range reaching USER_SPACE_END or
// wrapping, other bits in rights; -EEXIST over a page mapped; -ENOMEM. On an error the pages mapped before stay,
// freed with the space.
int addressSpaceMapZeroed(struct AddressSpace *space, uint64_t virtual, uint64_t size, uint64_t rights);

void addressSpaceGet(struct AddressSpace *space);

// The last reference frees the user half's pages and tables, the root and the struct. No core may have it loaded:
// a core's own reference keeps it until the core loads another.
void addressSpacePut(struct AddressSpace *space);
