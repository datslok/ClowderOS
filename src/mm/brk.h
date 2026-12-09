// brk(2): the heap's end moved, as Linux v6.12's sys_brk and do_brk_flags (mm/mmap.c) without CONFIG_COMPAT_BRK.
// Pure: no lock taken (the caller holds mmapLock, syscall/brk.c), so the Windows tests run it on fake spaces.
#pragma once

#include "mm/address_space.h"
#include "mm/mmap.h"

#include <stdint.h>

// sys_brk, mmapLock held for writing: the break moved to address and returned, or the old break returned when it
// cannot be, as Linux answers with no error code. The break is kept as given; its region ends at the page above.
// - Refused below startBrk, and where the heap and the program's data pass RLIMIT_DATA, in bytes, shrinking too.
//   Within the same page, only the value changes.
// - Shrinking unmaps the pages above (addressSpaceUnmap), refused when no region lies there or the unmap cannot be.
// - Growing is refused past MMAP_TASK_SIZE, below mmap_min_addr, closer than a page to the next region or into a
//   stack's guard gap, past RLIMIT_AS or RLIMIT_DATA (addressSpaceMayExpand), for more than RAM (mmap's overcommit
//   guess, on the pages added), past max_map_count or for no record. The region added joins one below only from
//   startBrk up (vma_prev_limit), never the program's bss.
// The region added takes the space's default flags (mlockall's MCL_FUTURE).
// O(log n), n the space's regions, and the pages freed.
uint64_t brkChange(struct AddressSpace *space, uint64_t address);

// What sys_brk populates after brkChange moved the break up from oldBrk, its write lock let go: the pages added when
// the space's default flags lock them (mm->def_flags' VM_LOCKED), else nothing (a length of 0). O(1).
struct PopulateRange brkPopulateRange(const struct AddressSpace *space, uint64_t oldBrk);
