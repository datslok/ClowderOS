// mremap(2), as Linux v6.12's sys_mremap, mremap_to, vma_to_resize and move_vma (mm/mremap.c), for anonymous memory.
// Pure: no lock taken (the caller holds mmapLock, syscall/mmap.c), so the Windows tests run it on fake spaces.
#pragma once

#include "mm/address_space.h"
#include "mm/mmap.h"

#include <stdint.h>

// Linux's values (include/uapi/linux/mman.h).
enum : uint64_t {
    MREMAP_MAYMOVE = 1,
    MREMAP_FIXED = 2,
    MREMAP_DONTUNMAP = 4,
};

struct MremapRequest {
    uint64_t address;
    uint64_t oldLength;
    uint64_t newLength;
    uint64_t flags;
    // Where to, with MREMAP_FIXED; a hint with MREMAP_DONTUNMAP alone; else ignored.
    uint64_t newAddress;
};

// mmapLock held for writing: the block at address given a new length, where it is or at a new address, its pages kept.
// The block's address, or a negative Linux error code, nothing changed, as Linux checks in this order:
// - -EINVAL for other flags, MREMAP_FIXED or MREMAP_DONTUNMAP without MREMAP_MAYMOVE, MREMAP_DONTUNMAP with two
//   lengths, an address off a page, a new length of 0 once page-aligned; -EFAULT when no region holds address;
// - with MREMAP_FIXED or MREMAP_DONTUNMAP: -EINVAL for a new address off a page or past MMAP_TASK_SIZE, or the two
//   ranges overlapping; -ENOMEM within 5 regions of max_map_count;
// - a shrink, else: munmap of the tail, its errors; the same length is done;
// - -EINVAL for an old length of 0, which duplicates a shared mapping in Linux, and for MREMAP_DONTUNMAP of one: both
//   need shared memory's pages at two addresses, which comes with fork; -EFAULT for a block past its region's end;
// - grown in place where its region ends with it and nothing is in the way; else -ENOMEM without MREMAP_MAYMOVE;
// - the new address's errors, as mmap's (mmapPickAddress); -ENOMEM within 3 regions of max_map_count, for growth
//   charged and larger than RAM (mmapEnoughMemory), or as addressSpaceMove.
// A block holding a whole 2 MiB table goes, where there is room, to an address as far into its 2 MiB as the old one, so
// its tables move whole. A locked block grown has its new pages faulted in by the caller once the write lock is let go
// (mmapPopulate of *populate, empty otherwise), as sys_mremap's mm_populate. O(log n), and what addressSpaceMove costs.
int64_t mremapChange(struct AddressSpace *space, const struct MremapRequest *request, struct PopulateRange *populate);
