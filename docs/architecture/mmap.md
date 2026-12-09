# mmap, mprotect, madvise, mremap, munmap, mlock and brk

Covers: `src/mm/mmap.c`, `src/mm/mmap.h`, `src/syscall/mmap.c`, `src/mm/mprotect.c`, `src/mm/mprotect.h`, `src/mm/madvise.c`, `src/mm/madvise.h`, `src/mm/mremap.c`, `src/mm/mremap.h`, `src/mm/mlock.c`, `src/mm/mlock.h`, `src/mm/brk.c`, `src/mm/brk.h`, `src/syscall/brk.c`

How a program asks for memory and gives it back: `brk(2)` (12, below) for its heap, and `mmap(2)` (9) and `munmap(2)` (11) for anonymous memory, as Linux v6.12's `ksys_mmap_pgoff`, `do_mmap`, `mmap_region` and `do_vmi_munmap`, with x86-64's address search (`arch_get_unmapped_area_topdown`). The regions underneath are `address-spaces.md`'s. No page is mapped here but `MAP_POPULATE`'s: the fault maps the rest on first touch.

## The layers

- **`mm/mmap.c`** holds the whole of each call, without a lock: `mmapMap`, `mmapPopulate`, `mmapUnmap`. The Windows tests run it on fake spaces (`tests/mmap_test.c`).
- **`syscall/mmap.c`** takes the calling thread's `mmapLock`: for writing around `mmapMap` and `mmapUnmap`; then, as Linux's `mm_populate`, lets go and takes it for reading to populate, so faults elsewhere in the space go on meanwhile.

## The checks, in Linux's order

- **Before the address:** an offset off a page is `-EINVAL`; no `MAP_ANONYMOUS` is `-EBADF` (no files yet); `MAP_HUGETLB` is `-ENOMEM` for the default size or 2 MiB (Linux's answer while its pool is empty, as by default), `-EINVAL` for another. Then a length of 0 is `-EINVAL`, one wrapping when page-aligned `-ENOMEM`, and a space past `max_map_count` `-ENOMEM`. Linux's `-EOVERFLOW` for the offset wrapping cannot happen on 64-bit.
- **After it:** past `TASK_SIZE` is `-ENOMEM`; a `MAP_FIXED` address off a page `-EINVAL`; below `mmap_min_addr` `-EPERM` (`cap_mmap_addr`: no program has `CAP_SYS_RAWIO` until credentials exist); `MAP_FIXED_NOREPLACE` over a region `-EEXIST`.
- **The type:** shared, private or droppable; anything else `-EINVAL` (`MAP_SHARED_VALIDATE` is for files). Shared or droppable memory may not grow down, nor droppable be locked. Shared memory behaves as private until `fork`, but its region is marked (`REGION_SHARED`) for `madvise`; droppable pages (`REGION_DROPPABLE`, with `VM_WIPEONFORK` and `VM_DONTDUMP` as Linux's) stay until memory is reclaimed.
- **The overcommit guess** (Linux's default `OVERCOMMIT_GUESS`, no swap): a mapping charged and larger than RAM is `-ENOMEM`. Charged are a private writable mapping (`accountable_mapping`) and a shared one (shmem's `shmem_acct_size`), unless `MAP_NORESERVE` or droppable. RAM is the allocator's managed pages (`AddressSpaceMemory.totalPages`, Linux's `totalram_pages`). Linux charges a `MAP_FIXED` only for the charged pages it does not replace; the difference shows only past RAM's size.
- **Rights:** `PROT_READ`, `PROT_WRITE`, `PROT_EXEC` become the region's flags, `MAP_GROWSDOWN` a stack's; `PROT_SEM` and other bits are ignored, as Linux's `mmap` ignores them.

## Where a mapping goes

- **`MAP_FIXED`** takes its address; whatever lies there is unmapped first (`addressSpaceMapRegion`). The region's record is had before anything is unmapped, so a failure changes nothing; Linux 6.12 undoes its unmap instead (`vms_abort_munmap_vmas`).
- **A hint**, rounded down to a page and up to `mmap_min_addr`, is taken when it fits below `TASK_SIZE` and no region nor a stack's guard gap reaches the range.
- **Else the search down from `mmapBase`**, from 4 GiB with `MAP_ABOVE4G`; failing that, as a failed `mmap` likely ends the program, the search up from `mmapLegacyBase` (a third of user space and the same random shift, set by the loader: `exec.md`).
- **`MAP_32BIT`** searches up in [1 GiB, 2 GiB), from a random page in its first 32 MiB in a randomized space (one random word from `AddressSpaceMemory.random`, drawn for nothing else).
- Each new region merges with a neighbour of the same flags. **Cost:** O(log n) for n regions (the gap search, `address-spaces.md`), plus the unmap's pages for `MAP_FIXED`.

## Populate and munmap

- **`MAP_POPULATE`** without `MAP_NONBLOCK`, and `MAP_LOCKED`, fault every page in after the mapping: a write fault in a writable region, a read one (the zero page) in another; `PROT_NONE` regions and those locked on fault are skipped, and running out of memory skips the rest of a region, as Linux ignores populate's errors. O(pages log n). `MAP_LOCKED` also locks the region (below).
- **`munmap`** page-aligns the length and calls `addressSpaceUnmap`, whose `-EINVAL` is Linux's: an address off a page, a range past `TASK_SIZE`, a length of 0 or wrapping.

## mprotect

What a program may do with its memory, changed: `mprotect(2)` (10), Linux v6.12's `do_mprotect_pkey` and `mprotect_fixup`. `mm/mprotect.c`'s `mprotectChange` holds the call without a lock; `syscall/mmap.c` takes `mmapLock` for writing. Why this way: `docs/research/MPROTECT.md`.

- **The checks, in Linux's order:** both `PROT_GROWS` bits or a start off a page `-EINVAL`; a length of 0 is done; a range wrapping `-ENOMEM`; other bits in `prot` `-EINVAL`; no region at the start `-ENOMEM`. `PROT_GROWSDOWN` reaches down to the start of a stack region, `-EINVAL` on another; nothing grows up on x86.
- **A region at a time** (`addressSpaceProtect`, `address-spaces.md`): a hole ends it with `-ENOMEM`, what came before staying changed.
- **The charge:** a region made writable passes the overcommit guess then, unless it was charged before (`REGION_ACCOUNT`, Linux's `VM_ACCOUNT`, set by `mmap`, `brk` and the loader too), is `MAP_NORESERVE` (`REGION_NO_RESERVE`) or is shared, which Linux charges to its file. Made read-only before anything was written there (`Region.written`, where Linux looks for an `anon_vma`), it loses the charge.
- **Cost:** O(k log n) for k regions touched of n, and the page entries in the range; a missing table is one step.

## madvise

What a program tells the kernel about its memory: `madvise(2)` (28), Linux v6.12's `do_madvise` and `madvise_vma_behavior`. `mm/madvise.c`'s `madviseRange` holds the call without a lock; `syscall/mmap.c` takes `mmapLock` for writing only where regions change (`madviseNeedsWriteLock`), else for reading, so faults go on meanwhile.

- **The checks, in Linux's order:** unknown advice, a start off a page or a range wrapping `-EINVAL`; a length of 0 is done. Then a region at a time: a hole is skipped and answered `-ENOMEM` at the end, where `mprotect` stops.
- **Pages dropped** (`addressSpaceDropPages`, `address-spaces.md`): `MADV_DONTNEED`, `MADV_DONTNEED_LOCKED` and `MADV_FREE` free them at once, the region and its tables kept, zeros on the next touch. Linux's `MADV_FREE` waits until memory runs short; ours will with reclaim.
- **Shared memory** is in Linux also held by a file, so `MADV_DONTNEED` loses nothing. Ours is in the page tables alone until `fork`, so its pages stay mapped. `MADV_REMOVE` does erase them; on private memory it is `-EINVAL`, as `MADV_FREE` is on shared.
- **Pages mapped ahead:** `MADV_POPULATE_READ` and `MADV_POPULATE_WRITE` fault each page in and, unlike `MAP_POPULATE`, tell the first refusal: `-ENOMEM` for a hole or no memory, `-EINVAL` for a region without `PROT_READ` or `PROT_WRITE`.
- **Advice kept as region flags,** with Linux's values, regions cut and joined as by `mprotect`, no page touched: `MADV_SEQUENTIAL`, `MADV_RANDOM`, `MADV_NORMAL` (for files), `MADV_DONTFORK`, `MADV_WIPEONFORK` (for `fork`), `MADV_DONTDUMP` (for core dumps) and their opposites. No room for a region is `-EAGAIN`. Shared memory refuses `MADV_WIPEONFORK`; droppable memory refuses `MADV_KEEPONFORK` and `MADV_DODUMP`.
- **Nothing to do:** `MADV_WILLNEED`, `MADV_COLD` and `MADV_PAGEOUT` are about swap, and answer 0. **Refused,** as by a Linux built without them: huge pages', KSM's and the memory failure tests' advice.
- **Cost:** O(k log n) for k regions touched of n, and the page entries in the range where pages are dropped, a missing table one step; populating, O(pages log n).

## mremap

A block of memory given another length or place, its pages kept: `mremap(2)` (25), what `realloc` calls for a large block. Linux v6.12's `sys_mremap`, `mremap_to`, `vma_to_resize` and `move_vma`. `mm/mremap.c`'s `mremapChange` holds the call without a lock; `syscall/mmap.c` takes `mmapLock` for writing.

- **The checks, in Linux's order,** are listed in `mm/mremap.h`. A block reaching past its region is `-EFAULT`; the same length is done without a look at the range, as Linux.
- **Shrinking** unmaps the tail. **Growing in place** needs the block to end with its region and nothing above in the way; no guard gap is kept below a stack and no region limit applies, as Linux. Else it moves with `MREMAP_MAYMOVE`, or is `-ENOMEM`.
- **A move** (`addressSpaceMove`, `address-spaces.md`) moves page-table entries, never bytes. `MREMAP_FIXED` replaces what is at the new address; `MREMAP_DONTUNMAP` leaves the old region, empty.
- **Where to:** a block holding a whole 2 MiB table goes as far into its 2 MiB as it was, so its tables move whole: 1 GiB is about 512 entries instead of 262144. The search asks for 2 MiB more, as Linux's `thp_get_unmapped_area`, and takes the highest such address; without that room, `mmap`'s own search. The price is up to 2 MiB of addresses, no memory. Linux has this alignment only by luck.
- **A failure changes nothing.** Linux 6.12 moves the entries back when tables run out, and by then has unmapped the new range.
- **The charge** (the overcommit guess) is the growth, or the whole new block when the old region stays. A move needs 4 regions below `max_map_count`, the two flags 6, Linux's margins.
- **Shared memory** moves and grows. Its pages at two addresses, for an old length of 0 (a duplicate) or `MREMAP_DONTUNMAP`, come with `fork`; until then both are `-EINVAL`. Its growth reads zeros, where Linux sends `SIGBUS` past the end of the memory's file.
- **Cost:** O(k log n) for k regions touched of n, an entry a whole table, at most 1022 at the edges; where the alignments differ, every entry of the tables there.

## mlock

Memory kept in RAM: `mlock(2)` (149), `munlock(2)` (150) and `mlock2(2)` (325), Linux v6.12's `do_mlock`, `apply_vma_lock_flags` and `mlock_fixup`. `mm/mlock.c` holds the call without a lock; `syscall/mmap.c` takes `mmapLock` for writing to lock the regions, then for reading to fault their pages in, as Linux's `__mm_populate`.

- **What a lock does now:** nothing is reclaimed or swapped yet, so a lock marks the region (`REGION_LOCKED`, Linux's `VM_LOCKED`), counts its pages and faults them in. Linux's mark on each page (`PG_mlocked`), which keeps reclaim off it, comes with reclaim.
- **The checks, in Linux's order:** `mlock2`'s flags other than `MLOCK_ONFAULT` are `-EINVAL` (an int: the register's upper half ignored). The start is rounded down to a page, the length up from the byte it was. A range wrapping is `-EINVAL`, an empty one done. No region at the start, a hole or the range passing the last region is `-ENOMEM`, what came before staying locked, as `mprotect`.
- **A region at a time,** cut and joined as by `mprotect` (`addressSpaceProtect`). Special mappings (the vDSO, Linux's `VM_SPECIAL`) and droppable memory are skipped without an error.
- **`locked_vm`:** `pageCounts.locked`, the pages of locked regions, kept where every region's edges or flags change (`address-spaces.md`), so unmaps, `mremap` and stack growth keep it. Linux updates it by hand in each of those calls.
- **The populate:** each page faulted in as `MAP_POPULATE`'s, but the first refusal ends it and is told as Linux's `__mlock_posix_error_return`: a region without access is `-ENOMEM` (it stays locked, as in Linux), no memory `-EAGAIN`. Holes are skipped. `MLOCK_ONFAULT` (`REGION_LOCK_ON_FAULT`) locks without faulting anything in.
- **Elsewhere:** `MAP_LOCKED` locks its region. `madvise` refuses `MADV_DONTNEED`, `MADV_FREE`, `MADV_REMOVE`, `MADV_COLD` and `MADV_PAGEOUT` on locked memory; `MADV_DONTNEED_LOCKED` drops its pages. `mprotect` making a locked private region writable writes its pages at once, under the write lock, as Linux's `mprotect_fixup`. A locked block grown by `mremap` has its new pages faulted in after the call; `MREMAP_DONTUNMAP` unlocks the block it leaves, and only it, as Linux's master since its `needs_pre_split` (6.12 unlocked the whole old region).
- **`mlockall(2)` (151), `munlockall(2)` (152),** Linux's `sys_mlockall` and `apply_mlockall_flags`: no flag, `MCL_ONFAULT` alone or any other bit is `-EINVAL`. `MCL_FUTURE` sets the space's `defaultFlags` (Linux's `def_flags`), which `mmap` and `brk` add to each new region; `MCL_ONFAULT` adds `REGION_LOCK_ON_FAULT`. The default does not stack: each call clears it unless it asks again, `MCL_CURRENT` alone included, and `munlockall` is the call with no flag. Unless only `MCL_FUTURE` was asked, every region is locked or unlocked whole, skipping as `mlock`, errors ignored (none can come: a whole region is never cut). `MCL_CURRENT` then faults in the whole space under the read lock, errors ignored (`mm_populate(0, TASK_SIZE)`): the answer is 0.
- **The default in `mmap` and `brk`:** a region made locked is populated whole, as `MAP_LOCKED`'s, droppable memory too (6.12's `mmap_region` clears the lock only for special mappings). `brk` populates its new pages after the write lock is let go, only when the break grew past its page (`brkPopulateRange`). A new space starts with no default: exec drops it, and `fork` will too (Linux's `VM_INIT_DEF_MASK` keeps only `VM_NOHUGEPAGE`).
- **Cost:** O(k log n) for k regions touched of n, plus O(pages log n) for the populate; the count is O(1) a change. `mlockall` is O(n log n) and its populate; `mmap` and `brk` pay one OR for the default.

## brk

The heap: one region from the loader's `startBrk` (`exec.md`) up to the break, as Linux v6.12's `sys_brk`, `check_brk_limits` and `do_brk_flags`. `mm/brk.c`'s `brkChange` holds the call without a lock; `syscall/brk.c` takes `mmapLock` for writing around it.

- **The answer:** the new break, or the old one when refused; never an error code, as Linux. `brk(0)` reads the break. The value is kept as given; its region ends at the page above.
- **The floor is `startBrk`,** as Linux without `CONFIG_COMPAT_BRK`. Linux's own default turns it on, where the floor of a program whose break was not randomized is the end of its data; its help calls off safe for any distribution since 2000, and our loader randomizes the break as off does.
- **Within one page** only the value changes. **Shrinking** unmaps the pages above the new end (`addressSpaceUnmap`); refused when no region lies there.
- **Growing** is refused past `TASK_SIZE`, below `mmap_min_addr` (`mmapCheckAddress`, shared with `mmap`), closer than a page to the next region or into a stack's guard gap (Linux's `vm_start_gap`: the heap never runs into the stack), for more pages than RAM (the overcommit guess, `mmapEnoughMemory`, on the pages added), past `max_map_count`, or for no record.
- **Its own region:** readable and writable, never executable (x86-64's `VM_DATA_DEFAULT_FLAGS`; `READ_IMPLIES_EXEC` never applies to 64-bit programs). It joins only a region from `startBrk` up (`addressSpaceAddRegionAbove`, Linux's `vma_prev_limit`), never the bss below, so the regions and their count match Linux's, and `/proc/self/maps` can show `[heap]` as Linux does.
- **Cost:** O(log n) for n regions, plus the pages freed by a shrink. Pages come on first touch, by the fault.

## Not yet

**`RLIMIT_AS` and `RLIMIT_DATA`** (`address-spaces.md`) refuse with `-ENOMEM`, as Linux:

- **`mmap`:** what it adds over what `MAP_FIXED` replaces.
- **`mremap`:** the growth, or the second block of `MREMAP_DONTUNMAP`, counted after what `MREMAP_FIXED` replaces is gone. A move adding nothing is never refused.
- **`mprotect`:** pages made writable, unless they could not be added as they were either (`RLIMIT_AS` already passed).
- **`brk`:** the pages added; and before anything else, a shrink too, the heap plus the program's own data in bytes against `RLIMIT_DATA` (`check_data_rlimit`).

On `ROADMAP.md`: transparent huge pages (Linux aligns anonymous mappings of 2 MiB multiples to 2 MiB), the huge page pool, `vm.overcommit_memory`'s other modes, `RLIMIT_MEMLOCK` (`mlock`'s `-EPERM` and its limit), the mark on each locked page with reclaim, and files. `fork` will leave the child's regions unlocked, its count and default flags at 0. `brk`'s wait for the lock becomes killable with signals.

## Tests

`tests/mmap_test.c`: every refusal and its code, the hint taken or not, the guard gap, the bottom-up fallback, `MAP_ABOVE4G`, `MAP_32BIT` with and without randomization, `MAP_FIXED` replacing and merging, a `MAP_FIXED` that cannot be done changing nothing, `MAP_FIXED_NOREPLACE`, the types, the rights, the overcommit guess, populate. `tests/brk_test.c`: the floor, growing apart from the bss, a move within a page, shrinking freeing pages, each refusal changing nothing. `tests/mprotect_test.c`: the refusals, regions cut and joined, the limits, pages kept out of reach and freed, the zero page, the charge, the flushes. `tests/madvise_test.c`: the refusals, pages dropped with the tables kept, holes, shared and droppable memory, each flag, populate's answers. `tests/mremap_test.c`: the refusals, growing in place, pages, whole tables and a whole GiB moved, the address picked, ranges replaced, within one region too, the old region kept, the limits and the charge, records and tables running out at each step, a locked block's growth to populate and `MREMAP_DONTUNMAP` unlocking. `tests/mlock_test.c`: the refusals, regions cut and joined, the count, the rounding, the regions skipped, the populate and its answers, `mlockall`'s flags, its regions and its default; `mmap` and `brk` taking the default have theirs in `mmap_test.c` and `brk_test.c`. In QEMU, `boot-elf-test` and `boot-elf-norandmaps-test` run `tests/programs/mmap_check.c`, `brk_check.c`, `mprotect_check.c`, `madvise_check.c`, `mremap_check.c` and `mlock_check.c` (`exec.md`).
