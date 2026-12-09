// mlock(2), mlock2(2) and munlock(2), as Linux v6.12's do_mlock, apply_vma_lock_flags and mlock_fixup (mm/mlock.c), for
// anonymous memory: regions marked locked, their pages counted (PageCounts.locked, Linux's locked_vm) and faulted in.
// Nothing is reclaimed yet, so a lock only marks, counts and populates; Linux's mark on each page (PG_mlocked) comes
// with reclaim. RLIMIT_MEMLOCK comes after (ROADMAP.md). Pure: no lock taken (the caller holds mmapLock,
// syscall/mmap.c), so the Windows tests run it on fake spaces.
#pragma once

#include "mm/address_space.h"

#include <stdint.h>

// Linux's value (include/uapi/asm-generic/mman-common.h).
enum : int {
    MLOCK_ONFAULT = 0x01,
};

// sys_mlock2's check: 0 and the lock flags asks for (REGION_LOCKED, with REGION_LOCK_ON_FAULT for MLOCK_ONFAULT), or
// -EINVAL for any other bit.
int mlockFlags(int flags, enum RegionFlags *lock);

// apply_vma_lock_flags, mmapLock held for writing: [start, start + length) rounded out to whole pages, each region in
// it given lock (REGION_LOCK_FLAGS' bits; 0 to unlock). 0, or a negative Linux error code, as Linux checks in this
// order:
// - -EINVAL for a range wrapping once rounded; 0 for one rounded to nothing;
// - -ENOMEM when no region holds the start; then a region at a time, what came before staying changed: -ENOMEM at a
//   hole or past the last region, or as addressSpaceProtect (no record, max_map_count).
// Special mappings (Linux's VM_SPECIAL) and droppable memory are skipped, unchanged, without an error.
// O(k log n) for k regions touched of n.
int mlockChange(struct AddressSpace *space, uint64_t start, uint64_t length, enum RegionFlags lock);

// do_mlock's __mm_populate, mmapLock held for reading, after mlockChange locked the range: rounded the same way, its
// pages faulted in as mmapPopulateChecked's, errors told as mlock's (__mlock_posix_error_return): -ENOMEM for a region
// without access, -EAGAIN when memory runs out. *faults raised by the faults that took. O(pages log n).
int mlockPopulate(struct AddressSpace *space, uint64_t start, uint64_t length, uint64_t *faults);
