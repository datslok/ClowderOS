// The vmalloc area's addresses, as Linux's vmap areas (docs/research/VMALLOC.md): ranges handed out and taken back,
// nothing mapped here (stage 8 maps them). The free ranges sit in a red-black tree by address, each node keeping the
// largest free range below it, so one walk down finds the lowest range that fits, alignment included; the ranges
// handed out sit in a second tree by address, so a free of an address never handed out is refused. An unmapped guard
// page follows every range, as Linux's, so running off its end faults instead of writing into the next.
//
// A range its owner unmapped waits on a list, what it held too, as Linux's lazy purge (docs/research/TLB.md): one
// flush on every core then covers every waiting range, and only then each owner gives back what it held and the
// range comes back free. So no core reaches a page through a stale entry once someone else has it, and one interrupt
// a core serves many frees.
//
// One record a range, from setup's allocator (kmalloc in the kernel), had before the lock, as Linux's preload: so
// nothing allocates under it, and a purge from the buddy's reclaim never meets it held. A request and a free are
// O(log n), n the ranges; nothing runs when idle. Both trees and the waiting list are under one lock, Linux's
// vmap_area_lock and free_vmap_area_lock in one, held for one function's walk, never while a range is mapped or
// flushed.
#pragma once

#include "arch/spinlock.h"
#include "lib/rbtree.h"
#include "mm/tlb.h"

#include <stdint.h>

// What a range handed out holds, set by its owner: a vfree of anything but vmalloc's pages is refused, and an ioUnmap
// of anything but a device's memory (mm/io_map.h).
enum VmallocUse : uint8_t {
    VMALLOC_USE_NONE,
    VMALLOC_USE_PAGES,
    VMALLOC_USE_IO,
};

// A range of the area, free or handed out, its guard page included: [start, end). 64 bytes, kmalloc's 64-byte class.
struct VmallocRange {
    struct RbNode node;
    uint64_t start;
    uint64_t end;
    // One or the other, so the record stays 64 bytes: a waiting range sits only in the busy tree, which keeps no
    // largest range.
    union {
        // In the free tree: the largest free range's size in this node's subtree, its own included.
        uint64_t largestBelow;
        // Handed out and waiting for the purge: the next waiting range.
        struct VmallocRange *nextWaiting;
    };
    // Handed out: what it holds and its owner's record of it (mm/vmalloc.h's page list), none until set; claimed by a
    // free, so a second is refused, and kept for the purge.
    enum VmallocUse use;
    bool claimed;
    void *owner;
};
static_assert(sizeof(struct VmallocRange) == 64);

struct VmallocSetup {
    // The area, page-aligned.
    uint64_t start;
    uint64_t size;
    // A record, nullptr when memory runs out; and back.
    struct VmallocRange *(*allocateRecord)(void *context);
    void (*freeRecord)(void *context, struct VmallocRange *record);
    // Told of a free of an address not handed out, which then frees nothing: the kernel panics.
    void (*badFree)(void *context, uint64_t address);
    // The purge's flush on every core (mm/tlb.h).
    const struct TlbOps *tlb;
    // After the purge's flush, what a waiting range's owner held given back (vmalloc's pages): the pages given back.
    uint64_t (*giveBack)(void *context, enum VmallocUse use, void *owner);
    // The pages ranges may wait with before a free purges: vmallocWaitingMost of the online cores in the kernel.
    uint64_t (*waitingMost)(void *context);
    void *context;
};

struct VmallocArea {
    struct VmallocSetup setup;
    struct SpinLock lock;
    struct RbTree free;
    struct RbTree busy;
    // Bytes free, and ranges handed out, the waiting ones among them.
    uint64_t freeBytes;
    uint64_t busyRanges;
    // The ranges waiting for the purge, their pages (guard pages not counted) and their count.
    struct VmallocRange *waiting;
    uint64_t waitingPages;
    uint64_t waitingRanges;
};

// Linux's lazy_max_pages: fls(cores) × 32 MiB of pages, "the maximum amount of virtual address space we gather up
// before attempting to purge with a TLB flush"; 8,192 pages for one core, 40,960 for 16. More cores make a flush cost
// more, so more frees share one.
uint64_t vmallocWaitingMost(unsigned cores);

// The whole area one free range. 0; -EINVAL for an area not page-aligned, empty or wrapping; -ENOMEM for no record.
int vmallocAreaInit(struct VmallocArea *area, const struct VmallocSetup *setup);

// size bytes, rounded up to pages, and a guard page after them: 0 and the lowest address at phase modulo align that
// leaves room. With align above a page the walk looks for a range sure to fit (size + align - a page), so a lower one
// that fits only by where it starts may be passed over, as Linux's. When nothing fits and ranges wait, they are purged
// and the walk tried once more, as Linux's reclaim_and_purge_vmap_areas. -EINVAL for a size of 0, align not a power
// of two of at least a page, or phase not page-aligned or not below align; -ENOMEM when nothing fits or no record is
// left.
int vmallocAreaReserve(struct VmallocArea *area, uint64_t size, uint64_t align, uint64_t phase, uint64_t *address);

// Hands out [start, start + size), rounded up to pages, and its guard page: for mappings made before the area
// existed. -EINVAL for start not page-aligned, a size of 0 or a range outside the area; -EBUSY when any of it is not
// free; -ENOMEM for no record.
int vmallocAreaTake(struct VmallocArea *area, uint64_t start, uint64_t size);

// The range handed out at address, or nullptr: for its owner's use and record.
struct VmallocRange *vmallocAreaFind(struct VmallocArea *area, uint64_t address);

// Records what the range handed out at address holds, once its owner has made it.
void vmallocAreaSetUse(struct VmallocArea *area, uint64_t address, enum VmallocUse use, void *owner);

// The range handed out at address if it holds use and is not claimed, marked claimed, so a second claim, another
// core's free of the same address at once, finds nothing: nullptr then. Its use and owner stay, for the freeing;
// vmallocAreaWait or vmallocAreaRelease takes it back after. As Linux's find_unlink_vmap_area.
struct VmallocRange *vmallocAreaClaim(struct VmallocArea *area, uint64_t address, enum VmallocUse use);

// A claimed range its owner has unmapped waits for the purge, what it holds with it; past setup's waitingMost pages
// waiting, a purge. Takes no record and never fails, so a free with interrupts off only queues.
void vmallocAreaWait(struct VmallocArea *area, struct VmallocRange *range);

// Every waiting range: one flush on every core over the span from the lowest to the highest, then each owner's
// giveBack, then the ranges back free. Returns the pages giveBack gave back; 0 with the ranges left waiting when the
// flush cannot reach the other cores (tlbTryFlushKernelRange), as with this core's interrupts off. The buddy's
// reclaimer in the kernel.
uint64_t vmallocAreaPurge(struct VmallocArea *area);

// Takes back the range handed out at address, merged with the free ranges beside it: returns its size, the guard
// page not counted. Anything else goes to setup's badFree and returns 0.
uint64_t vmallocAreaRelease(struct VmallocArea *area, uint64_t address);
