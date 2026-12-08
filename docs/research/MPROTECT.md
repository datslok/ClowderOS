# mprotect, madvise and mremap

What memory allocators call after `mmap`: rights changed, pages given back, a block grown or moved. Read in Linux v6.12's source, glibc, musl and FreeBSD (Dec 8, 2026). [read] marks what was seen in source, [inf] what is inferred.

## Who calls them

- **glibc, static programs too:** `_dl_protect_relro` at startup makes the relocated data read-only by `mprotect` [read, `csu/libc-start.c`]. `realloc` of a large block is `mremap`; `free` in a secondary arena uses `MADV_DONTNEED`; `MADV_HUGEPAGE` only where the system's huge pages are in "madvise" mode [read, `malloc.c`].
- **musl:** `malloc`'s bookkeeping pages and each new thread's stack are mapped `PROT_NONE`, then opened by `mprotect`; `realloc` uses `mremap`, `free` `MADV_FREE` [read, mallocng, `pthread_create`].

## Linux v6.12

- **`mprotect` (`do_mprotect_pkey`):** region by region from the start; a hole stops it with `-ENOMEM`, what came before it staying changed. `PROT_GROWSDOWN` reaches down to a stack region's start. A private region made writable is charged then (the overcommit guess) and marked `VM_ACCOUNT` [read].
- **Pages already there:** an anonymous page only this program has is made writable at once, saving a fault (`can_change_pte_writable`); the zero page never is [read].
- **`PROT_NONE` pages** stay in the tables, their entry not present but holding the page's address. The address bits are stored inverted (`pgtable-invert.h`), as a CPU with L1TF reads the cache through a not-present entry's address speculatively [read; L1TF, inf]. The test laptop's Kaby Lake has it [inf].
- **The TLB:** changing the write or no-execute bit of a present entry flushes, either way; a not-present entry made present does not (`pte_needs_flush`) [read].
- **`madvise`:** holes are skipped and answered `-ENOMEM` at the end. `MADV_DONTNEED` drops the pages under the read lock, so faults go on elsewhere; `MADV_FREE` only marks them, to be dropped when memory runs short unless written again. The flag advice (`DONTFORK`, `WIPEONFORK`, `DONTDUMP`) splits and merges regions as `mprotect` does. Without its config, `MADV_HUGEPAGE` and `MADV_MERGEABLE` are `-EINVAL` [read].
- **`mremap`:** shrinking unmaps the tail. Growing extends the region in place where the room above is free, else moves it with `MREMAP_MAYMOVE`. A move moves page-table entries, never bytes: a whole 2 MiB or 1 GiB table at once where both addresses align, even reaching back to a boundary (`try_realign_addr`). Out of tables halfway, it moves the entries back [read].

## FreeBSD

`pmap_protect` with no rights removes the mappings (`pmap_remove`): its pages are also held by a VM object, from which a later fault maps them again [read; the object, inf]. Our anonymous pages are held by the page tables alone, so this would lose them.

## The plan for ClowderOS

Linux's behaviour, one stage a call (`ROADMAP.md`):

- **`mprotect`:** regions cut and merged with new flags; `PROT_NONE` entries as Linux's, not present and inverted, which the page tables' walks then know (release, translate, change). Rejected: a present entry without `PAGE_USER`, as the kernel's copies could read through it where the CPU lacks SMAP, and Meltdown could too. `VM_ACCOUNT` and `VM_NORESERVE` join the region's flags, for `mremap`'s charge and Linux's merging. Costs O(k log n) for k regions touched of n, and the page entries in the range, skipping empty tables.
- **`madvise`:** `DONTNEED` through the unmap's gather, tables kept; `POPULATE_READ` and `POPULATE_WRITE` by the fault; the flag advice recorded for `fork` and core dumps; huge pages and KSM `-EINVAL`, as a Linux built without them. `MADV_FREE` frees at once, which its man page allows, until there is reclaim to do it lazily: keeping the pages with nothing to take them back would only lose memory. Shared memory's pages stay through `DONTNEED`, as ours are held by the page tables alone, where Linux's are in a file too.
- **`mremap`:** entries moved, whole tables where aligned; the tables the move needs had before anything moves, so running out changes nothing. A large block's new address is picked so that its tables align, which Linux's search gives only by luck. Duplicating a shared mapping (an old length of 0) and `MREMAP_DONTUNMAP` of one wait for real shared memory, with `fork`.
- **A difference left:** Linux keeps a moved region's old page offset, so it may not merge with its new neighbour. Ours merges, so a later `mremap` across both works where Linux answers `-EFAULT`.
