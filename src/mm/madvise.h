// madvise(2), as Linux v6.12's do_madvise and madvise_vma_behavior (mm/madvise.c), for anonymous memory: pages dropped
// or mapped ahead, advice kept as region flags. Pure: no lock taken (the caller holds mmapLock, syscall/mmap.c), so the
// Windows tests run it on fake spaces.
#pragma once

#include "mm/address_space.h"

#include <stdint.h>

// Linux's values (include/uapi/asm-generic/mman-common.h). Missing, so refused: KSM's (12, 13), huge pages' (14, 15,
// 25) and the memory failure tests' (100, 101), as by a Linux built without them.
enum : int {
    MADV_NORMAL = 0,
    MADV_RANDOM = 1,
    MADV_SEQUENTIAL = 2,
    MADV_WILLNEED = 3,
    MADV_DONTNEED = 4,
    MADV_FREE = 8,
    MADV_REMOVE = 9,
    MADV_DONTFORK = 10,
    MADV_DOFORK = 11,
    MADV_DONTDUMP = 16,
    MADV_DODUMP = 17,
    MADV_WIPEONFORK = 18,
    MADV_KEEPONFORK = 19,
    MADV_COLD = 20,
    MADV_PAGEOUT = 21,
    MADV_POPULATE_READ = 22,
    MADV_POPULATE_WRITE = 23,
    MADV_DONTNEED_LOCKED = 24,
};

// Linux's madvise_need_mmap_write: whether advice changes regions, so mmapLock is held for writing; else for reading.
bool madviseNeedsWriteLock(int advice);

// mmapLock held as madviseNeedsWriteLock says: the advice followed for [start, start + length), page-aligned. 0, or a
// negative Linux error code, as Linux checks in this order:
// - -EINVAL for unknown advice, a start off a page, a range wrapping; 0 for a length of 0;
// - MADV_POPULATE_READ and _WRITE: each page faulted in, the first refusal ending it: -ENOMEM for no region or memory,
//   -EINVAL for a region without the right;
// - else a region at a time, holes skipped and answered -ENOMEM at the end. -EINVAL at once for advice the region's
//   kind refuses: MADV_REMOVE on private memory, MADV_FREE and MADV_WIPEONFORK on shared, MADV_KEEPONFORK and
//   MADV_DODUMP on droppable, MADV_DONTNEED, MADV_FREE, MADV_REMOVE, MADV_COLD and MADV_PAGEOUT on locked; -EAGAIN when
//   its flags cannot change (addressSpaceProtect's -ENOMEM).
// O(k log n) for k regions touched of n, and the tables' entries in the range where pages are dropped, missing tables
// skipped; populating, O(pages log n), *faults raised by the page faults that took (addressSpaceFaultIn).
int madviseRange(struct AddressSpace *space, uint64_t start, uint64_t length, int advice, uint64_t *faults);
