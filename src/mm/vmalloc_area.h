// The vmalloc area's addresses, as Linux's vmap areas (docs/research/VMALLOC.md): ranges handed out and taken back,
// nothing mapped here (stage 8 maps them). The free ranges sit in a red-black tree by address, each node keeping the
// largest free range below it, so one walk down finds the lowest range that fits, alignment included; the ranges
// handed out sit in a second tree by address, so a free of an address never handed out is refused. An unmapped guard
// page follows every range, as Linux's, so running off its end faults instead of writing into the next.
//
// One record a range, from setup's allocator (kmalloc in the kernel). A request and a free are O(log n), n the ranges;
// nothing runs when idle. Both trees are under one lock, Linux's vmap_area_lock and free_vmap_area_lock in one, held
// for one function's walk, never while a range is mapped.
#pragma once

#include "arch/spinlock.h"
#include "lib/rbtree.h"

#include <stdint.h>

// What a range handed out holds, set by its owner: a vfree of anything but vmalloc's pages is refused, and an ioUnmap
// of anything but a device's memory (mm/io_map.h).
enum VmallocUse : uint8_t {
    VMALLOC_USE_NONE,
    VMALLOC_USE_PAGES,
    VMALLOC_USE_IO,
};

// A range of the area, free or handed out, its guard page included: [start, end).
struct VmallocRange {
    struct RbNode node;
    uint64_t start;
    uint64_t end;
    // In the free tree: the largest free range's size in this node's subtree, its own included.
    uint64_t largestBelow;
    // Handed out: what it holds and its owner's record of it (mm/vmalloc.h's page list), none until set.
    enum VmallocUse use;
    void *owner;
};

struct VmallocSetup {
    // The area, page-aligned.
    uint64_t start;
    uint64_t size;
    // A record, nullptr when memory runs out; and back.
    struct VmallocRange *(*allocateRecord)(void *context);
    void (*freeRecord)(void *context, struct VmallocRange *record);
    // Told of a free of an address not handed out, which then frees nothing: the kernel panics.
    void (*badFree)(void *context, uint64_t address);
    void *context;
};

struct VmallocArea {
    struct VmallocSetup setup;
    struct SpinLock lock;
    struct RbTree free;
    struct RbTree busy;
    // Bytes free, and ranges handed out.
    uint64_t freeBytes;
    uint64_t busyRanges;
};

// The whole area one free range. 0; -EINVAL for an area not page-aligned, empty or wrapping; -ENOMEM for no record.
int vmallocAreaInit(struct VmallocArea *area, const struct VmallocSetup *setup);

// size bytes, rounded up to pages, and a guard page after them: 0 and the lowest address at phase modulo align that
// leaves room. With align above a page the walk looks for a range sure to fit (size + align - a page), so a lower one
// that fits only by where it starts may be passed over, as Linux's. -EINVAL for a size of 0, align not a power of two
// of at least a page, or phase not page-aligned or not below align; -ENOMEM when nothing fits or no record is left.
int vmallocAreaReserve(struct VmallocArea *area, uint64_t size, uint64_t align, uint64_t phase, uint64_t *address);

// Hands out [start, start + size), rounded up to pages, and its guard page: for mappings made before the area
// existed. -EINVAL for start not page-aligned, a size of 0 or a range outside the area; -EBUSY when any of it is not
// free; -ENOMEM for no record.
int vmallocAreaTake(struct VmallocArea *area, uint64_t start, uint64_t size);

// The range handed out at address, or nullptr: for its owner's use and record.
struct VmallocRange *vmallocAreaFind(struct VmallocArea *area, uint64_t address);

// Records what the range handed out at address holds, once its owner has made it.
void vmallocAreaSetUse(struct VmallocArea *area, uint64_t address, enum VmallocUse use, void *owner);

// The range handed out at address if it holds use, marked as holding nothing, so a second claim, another core's
// free of the same address at once, finds nothing: nullptr then. Its owner stays, for the freeing; vmallocAreaRelease
// takes it back after. As Linux's find_unlink_vmap_area.
struct VmallocRange *vmallocAreaClaim(struct VmallocArea *area, uint64_t address, enum VmallocUse use);

// Takes back the range handed out at address, merged with the free ranges beside it: returns its size, the guard
// page not counted. Anything else goes to setup's badFree and returns 0.
uint64_t vmallocAreaRelease(struct VmallocArea *area, uint64_t address);
