// mlock(2), mlock2(2) and munlock(2), as Linux v6.12's do_mlock, apply_vma_lock_flags and mlock_fixup (mm/mlock.c), for
// anonymous memory: regions marked locked, their pages counted (PageCounts.locked, Linux's locked_vm) and faulted in.
// Nothing is reclaimed yet, so a lock only marks, counts and populates; Linux's mark on each page (PG_mlocked) comes
// with reclaim. RLIMIT_MEMLOCK comes after (ROADMAP.md). Pure: no lock taken (the caller holds mmapLock,
// syscall/mmap.c), so the Windows tests run it on fake spaces.
#pragma once

#include "mm/address_space.h"

#include <stdint.h>

// Linux's values (include/uapi/asm-generic/mman-common.h, mman.h).
enum : int {
    MLOCK_ONFAULT = 0x01,
    MCL_CURRENT = 1,
    MCL_FUTURE = 2,
    MCL_ONFAULT = 4,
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

// sys_mlockall's check: 0, or -EINVAL for no flag, MCL_ONFAULT alone or any other bit.
int mlockAllFlags(int flags);

// apply_mlockall_flags, mmapLock held for writing, flags checked by mlockAllFlags, or 0 for munlockall: the space's
// default lock flags (mm->def_flags, what mmap and brk give new regions) set for MCL_FUTURE, else cleared; then, unless
// only MCL_FUTURE was asked, every region locked (MCL_CURRENT) or unlocked (0) whole, skipping as mlockChange does.
// The caller then populates the whole space for MCL_CURRENT, ignoring errors, as Linux's mm_populate(0, TASK_SIZE).
// O(n log n) for n regions.
void mlockAll(struct AddressSpace *space, int flags);

// do_mlock's __mm_populate, mmapLock held for reading, after mlockChange locked the range: rounded the same way, its
// pages faulted in as mmapPopulateChecked's, errors told as mlock's (__mlock_posix_error_return): -ENOMEM for a region
// without access, -EAGAIN when memory runs out. *faults raised by the faults that took. O(pages log n).
int mlockPopulate(struct AddressSpace *space, uint64_t start, uint64_t length, uint64_t *faults);
