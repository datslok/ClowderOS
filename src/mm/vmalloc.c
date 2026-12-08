#include "mm/vmalloc.h"

#include "arch/paging.h"

// A 2 MiB block's order; a list entry keeps its block's order in the bits below a page.
static constexpr unsigned HUGE_ORDER = 9;
static constexpr uint64_t ORDER_BITS = PAGE_SIZE - 1;
// Linux's PAGE_KERNEL.
static constexpr uint64_t KERNEL_FLAGS = PAGE_WRITE | PAGE_GLOBAL | PAGE_NO_EXECUTE;

static uint64_t blockPhysical(uint64_t entry) {
    return entry & ~ORDER_BITS;
}

static unsigned blockOrder(uint64_t entry) {
    return (unsigned)(entry & ORDER_BITS);
}

static void freeBlocks(const struct Vmalloc *vmalloc, const struct VmallocPages *list) {
    for (uint64_t index = 0; index < list->count; index++) {
        buddyFree(vmalloc->buddy, blockPhysical(list->blocks[index]), blockOrder(list->blocks[index]));
    }
}

// The list's blocks back, then the list.
static void freeList(const struct Vmalloc *vmalloc, struct VmallocPages *list) {
    freeBlocks(vmalloc, list);
    vmalloc->freeList(vmalloc->context, list);
}

// A list of huge 2 MiB blocks then small 4 KiB ones, or nullptr when memory runs out, with whatever was had given
// back.
static struct VmallocPages *takeBlocks(const struct Vmalloc *vmalloc, uint64_t huge, uint64_t small, unsigned flags) {
    struct VmallocPages *list =
        vmalloc->allocateList(vmalloc->context, sizeof(*list) + (huge + small) * sizeof(list->blocks[0]));
    if (list == nullptr) {
        return nullptr;
    }
    list->count = 0;
    for (uint64_t index = 0; index < huge + small; index++) {
        unsigned order = index < huge ? HUGE_ORDER : 0;
        uint64_t physical = 0;
        if (buddyAllocate(vmalloc->buddy, order, flags, &physical) != 0) {
            freeList(vmalloc, list);
            return nullptr;
        }
        list->blocks[list->count++] = physical | order;
    }
    return list;
}

// A huge page's 2 MiB entry cleared of the empty table an earlier buffer left (tables stay after an unmap), as Linux's
// vmap_try_huge_pmd: unhooked, flushed, then freed, so no walk reaches the table once the buddy hands it out again. The
// whole 2 MiB, so the whole TLB: Linux's one invlpg drops the paging-structure caches of the loaded PCID only (Intel's
// SDM, 4.10.4.1), and another number may hold the table too. 0, or -EEXIST for anything mapped there.
static int makeRoomForHuge(const struct Vmalloc *vmalloc, uint64_t virtual) {
    uint64_t table = 0;
    int error = pageTableUnhookEmptyTable(vmalloc->tables, vmalloc->root, virtual, &table);
    if (error != 0 || table == 0) {
        return error;
    }
    tlbFlushKernelRange(vmalloc->area->setup.tlb, virtual, PAGE_SIZE_2M);
    vmalloc->tables->free(vmalloc->tables->context, table);
    return 0;
}

// One block at virtual, a huge one with room made for it first.
static int mapBlock(const struct Vmalloc *vmalloc, uint64_t entry, uint64_t virtual) {
    if (blockOrder(entry) == HUGE_ORDER) {
        int error = makeRoomForHuge(vmalloc, virtual);
        if (error != 0) {
            return error;
        }
    }
    return pageTableMap(vmalloc->tables, vmalloc->root, virtual, blockPhysical(entry), PAGE_SIZE << blockOrder(entry),
                        KERNEL_FLAGS, PAGE_SIZE_2M);
}

// The list's blocks one after another from virtual: 0, or mapBlock's error with what was mapped unmapped and flushed.
static int mapBlocks(const struct Vmalloc *vmalloc, const struct VmallocPages *list, uint64_t virtual) {
    uint64_t at = virtual;
    for (uint64_t index = 0; index < list->count; index++) {
        uint64_t size = PAGE_SIZE << blockOrder(list->blocks[index]);
        int error = mapBlock(vmalloc, list->blocks[index], at);
        if (error != 0) {
            if (at > virtual) {
                pageTableUnmap(vmalloc->tables, vmalloc->root, virtual, at - virtual);
                tlbFlushKernelRange(vmalloc->area->setup.tlb, virtual, at - virtual);
            }
            return error;
        }
        at += size;
    }
    return 0;
}

void *vmallocAllocate(const struct Vmalloc *vmalloc, size_t size, bool zero) {
    if (size == 0 || size > vmalloc->area->setup.size) {
        return nullptr;
    }
    uint64_t length = (size + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    uint64_t huge = length / PAGE_SIZE_2M;
    unsigned flags = zero ? BUDDY_ZERO : 0;
    struct VmallocPages *list = takeBlocks(vmalloc, huge, length % PAGE_SIZE_2M / PAGE_SIZE, flags);
    if (list == nullptr && huge > 0) {
        // Linux's fallback: no 2 MiB block, so all of it in 4 KiB pages.
        huge = 0;
        list = takeBlocks(vmalloc, 0, length / PAGE_SIZE, flags);
    }
    if (list == nullptr) {
        return nullptr;
    }
    uint64_t virtual = 0;
    if (vmallocAreaReserve(vmalloc->area, length, huge > 0 ? PAGE_SIZE_2M : PAGE_SIZE, 0, &virtual) != 0) {
        freeList(vmalloc, list);
        return nullptr;
    }
    if (mapBlocks(vmalloc, list, virtual) != 0) {
        vmallocAreaRelease(vmalloc->area, virtual);
        freeList(vmalloc, list);
        return nullptr;
    }
    vmallocAreaSetUse(vmalloc->area, virtual, VMALLOC_USE_PAGES, list);
    return (void *)(uintptr_t)virtual;
}

// Claimed first, so of two cores freeing one buffer at once the second is refused before anything is unmapped twice.
void vmallocFree(const struct Vmalloc *vmalloc, const void *address) {
    if (address == nullptr) {
        return;
    }
    struct VmallocRange *range = vmallocAreaClaim(vmalloc->area, (uint64_t)(uintptr_t)address, VMALLOC_USE_PAGES);
    if (range == nullptr) {
        vmalloc->badFree(vmalloc->context, address);
        return;
    }
    // Cannot fail: the range is page-aligned, its huge pages whole, and no shared table lies in the vmalloc area.
    pageTableUnmap(vmalloc->tables, vmalloc->root, range->start, range->end - range->start - PAGE_SIZE);
    vmallocAreaWait(vmalloc->area, range);
}

uint64_t vmallocGiveBack(const struct Vmalloc *vmalloc, void *owner) {
    struct VmallocPages *list = owner;
    uint64_t pages = 0;
    for (uint64_t index = 0; index < list->count; index++) {
        pages += 1ull << blockOrder(list->blocks[index]);
    }
    freeList(vmalloc, list);
    return pages;
}

static const struct Vmalloc *kernelVmalloc;

void vmallocUse(const struct Vmalloc *vmalloc) {
    kernelVmalloc = vmalloc;
}

void *vmalloc(size_t size) {
    return kernelVmalloc != nullptr ? vmallocAllocate(kernelVmalloc, size, false) : nullptr;
}

void *vzalloc(size_t size) {
    return kernelVmalloc != nullptr ? vmallocAllocate(kernelVmalloc, size, true) : nullptr;
}

void vfree(const void *address) {
    if (kernelVmalloc != nullptr) {
        vmallocFree(kernelVmalloc, address);
    }
}
