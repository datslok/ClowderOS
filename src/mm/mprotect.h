// mprotect(2), as Linux v6.12's do_mprotect_pkey and mprotect_fixup (mm/mprotect.c), for anonymous memory. Pure: no
// lock taken (the caller holds mmapLock, syscall/mmap.c), so the Windows tests run it on fake spaces.
#pragma once

#include "mm/address_space.h"

#include <stdint.h>

// mmapLock held for writing: the regions of [start, start + length), page-aligned, given prot's rights one by one. 0,
// or a negative Linux error code, as Linux checks in this order:
// - -EINVAL for PROT_GROWSDOWN with PROT_GROWSUP or a start off a page; 0 for a length of 0; -ENOMEM for a range
//   wrapping; -EINVAL for other bits in prot;
// - -ENOMEM when no region holds start; with PROT_GROWSDOWN the range reaches down to the start of its first region,
//   -EINVAL when that does not grow down; PROT_GROWSUP always -EINVAL, as nothing grows up on x86;
// - then a region at a time, what came before staying changed: -EACCES for rights a special mapping may never have
//   (the vDSO's data written or run), -EINVAL for a part of one; -ENOMEM at a hole, for a region made writable that is
//   larger than RAM (mmapEnoughMemory, unless charged before or MAP_NORESERVE), or as addressSpaceProtect.
// A locked private region made writable has its pages written (populated) at once, *faults raised by the faults that
// took, as Linux's mprotect_fixup. O(k log n) for k regions touched of n, and the tables' entries in the range, empty
// tables skipped; populating, O(pages log n).
int mprotectChange(struct AddressSpace *space, uint64_t start, uint64_t length, uint64_t prot, uint64_t *faults);
