# The vmalloc area: allocating kernel addresses

How the kernel should hand out and take back ranges of its vmalloc area (32 TiB at `ffffc00000000000`, `docs/architecture/memory.md`), for device memory, big buffers of scattered pages and later stacks: from Linux, illumos and FreeBSD's vmem, Haiku, Managarm and Asterinas. Written Nov 26, 2026, before the code; the plan for the slab's stages 6-8.

Tags: **[read]** is stated in a source, **[inf]** is our inference, **[unverified]** was recalled or summarised, not read in the source itself.

## Sources

- Linux (github.com/torvalds/linux, master): `mm/vmalloc.c`, `include/linux/vmalloc.h`, `arch/x86/mm/init_64.c`, `arch/x86/mm/ioremap.c`, `arch/x86/include/asm/fixmap.h`, `mm/mm_init.c`; Uladzislau Rezki, "Mitigate a vmap lock contention v3" (Jan 2024, LWN 956590).
- Bonwick and Adams, "Magazines and Vmem", USENIX 2001; illumos (github.com/illumos/illumos-gate): `usr/src/uts/common/os/vmem.c`, `vmem_impl.h`.
- FreeBSD (github.com/freebsd/freebsd-src, main): `sys/kern/subr_vmem.c`, `sys/vm/vm_kern.c`, `sys/amd64/amd64/pmap.c`.
- Haiku (github.com/haiku/haiku, master): `src/system/kernel/vm/VMKernelAddressSpace.cpp`, `VMKernelArea.h`, `src/system/kernel/arch/x86/paging/X86VMTranslationMap.cpp`.
- Managarm (github.com/managarm/managarm): `kernel/thor/generic/kernel-heap.cpp`.
- Asterinas (github.com/asterinas/asterinas, main): `ostd/src/util/range_alloc.rs`, `ostd/src/mm/kspace/kvirt_area.rs`.

## Finding a free range

- **Linux:** one tree of free ranges by address, a red-black tree in which each node keeps the largest free range in its subtree (`subtree_max_size`); `find_vmap_lowest_match` walks down once to the lowest address that fits, alignment included (it searches for `size + align - 1` when it must) [read]. One record (`struct vmap_area`, from its own slab cache) moves between the free tree and the busy one; splitting a free range in its middle needs a second, kept ready per core [read].
- **Linux's busy ranges** sit in per-core "nodes" since 2024, with pools of freed ranges by size up to 1 MiB: on 64 threads a vmalloc test went from 10 min 51 s to 51 s, the lock's share of time from 93% to 16.5% [read].
- **vmem (illumos, FreeBSD):** free ranges on power-of-two lists; instant fit takes the first range on the list sure to fit, so a request is constant time whatever the fragmentation [read]. The paper: 1560 ns a request against the old allocator's 715 ns with no fragmentation, but flat as fragments grow while the old one grew linearly; 482 ns with its caches of small sizes [read]. Busy ranges are found by a hash of their address, which also catches double frees [read]. FreeBSD's kernel arenas use best fit, a scan, and no small-size caches [read].
- **Haiku:** vmem's power-of-two lists over an AVL tree; constant time unless the request has a minimum address or an alignment, when it walks the lists [read].
- **Managarm:** a red-black tree of holes, each node keeping the largest naturally aligned power-of-two block below it; requests rounded up to a power of two [read]. **Asterinas:** a first-fit scan of every free range [read].
- **Ours:** Linux's tree. Alignment is the vmalloc area's daily work (2 MiB for ioremap and huge pages), which vmem's lists handle only by searching; lowest fit packs the area low [inf]. The same augmented red-black tree serves the scheduler (Linux's EEVDF keeps the smallest deadline in its subtrees [unverified]) and a process's memory map in phase 4 [inf].

## The red-black tree

- **Linux** (`lib/rbtree.c`, `include/linux/rbtree_augmented.h`): the node keeps its parent and its colour in one word, the colour in the pointer's lowest bit; the caller walks down and links a new node itself, then the tree recolours and rotates; augmented trees pass callbacks that recompute a node's value after a rotation and up the path after a change [unverified, from memory of the sources]. FreeBSD's `sys/tree.h` does the same with macros and `RB_AUGMENT` [unverified].
- **Its promise:** no path is more than twice another, so the depth stays at most 2 log2(n + 1), and a change takes at most 2 rotations to insert and 3 to erase [unverified, the textbook result].
- **Ours:** Linux's shape (colour in the parent word, the caller links, then the tree balances), with one callback recomputing a node's value from its children, called on the rotated nodes and every node up the path to the root: O(log n), no early stop until measured [inf].

## Guard pages

- **Linux:** one unmapped page after every area (`__get_vm_area_node` adds `PAGE_SIZE`); `VM_NO_GUARD` turns it off and is marked "DANGEROUS" [read]. FreeBSD: guard pages only where the caller asks (kernel stacks, exec map) [read].
- **Ours:** one after every range, always, as `io_map.c` already does [inf].

## Freeing and the TLB

- **Linux:** `vfree` clears the page tables at once but flushes the TLB lazily: freed ranges wait until `fls(cores) × 32 MB` of them pile up, then one flush covers them all [read]. The pages go back to the page allocator **before** that flush, so another core can still reach them through a stale TLB entry while they belong to someone else; only the addresses wait [read]. Only executable or read-only memory (`VM_FLUSH_RESET_PERMS`) is flushed first [read].
- **FreeBSD and Haiku** flush at once, before the pages go back (Haiku batches up to 64 pages) [read]. **Managarm** unmaps, shoots down asynchronously, and frees pages and range only after the shootdown [read]. **Asterinas** drops the frames without a flush, "very error-prone" in its own words [read].
- **Ours:** pages and range freed only after the flush, as Managarm. One core runs until phase 3, so the flush is an `invlpg` a page; batching flushes into one shootdown across cores is phase 3's TLB step, which keeps the rule [inf].

## Unmapping, the flush and huge pages

Read Nov 26, 2026 in Linux's `mm/vmalloc.c`, `include/linux/vmalloc.h` and `arch/x86/mm/tlb.c` (master):

- **Tables kept:** `vunmap_pmd_range` and `vunmap_pte_range` only clear entries (a huge one by `pmd_clear_huge`); no table page is freed [read]. Only mapping a huge page over an empty table frees it (`pmd_free_pte_page`, ioremap's path) [read].
- **The flush:** `flush_tlb_kernel_range` does one `invlpg` a page up to `tlb_single_page_flush_ceiling`, 33 pages, and flushes everything above: "large enough to cover the vast majority (at least 95%) of allocations", each single flush "about 100 ns", so at most "about 3,000 ns" [read]. With `invlpgb` (AMD) the range or all goes to every core by one instruction [read].
- **Huge pages:** only with `VM_ALLOW_HUGE_VMAP` (`vmalloc_huge`), "others like modules don't yet expect huge pages ... due to apply_to_page_range not supporting them"; at least `PMD_SIZE` takes 2 MiB pages, aligned to 2 MiB; a failed huge allocation is retried with base pages [read].
- **The pages list:** `struct vm_struct` holds `pages`, `nr_pages` and `page_order` beside the address and size [read].
- **Ours:** tables kept; Linux's 33-page ceiling; 2 MiB pages for every vmalloc of 2 MiB or more, as nothing of ours walks the tables expecting small pages, with Linux's fallback; a list of the pages a range [inf].

## Before the allocator exists

- **Linux:** areas mapped before `vmalloc_init` are recorded with `vm_area_register_early` on a list; `vmalloc_init`, after the slab, takes them as busy and makes the gaps between them free (`vmap_init_free_space`) [read]. Early ioremaps use fixmap slots, 64 pages × 8 [read].
- **Ours:** the boot keeps its cursor for the screen and records each mapping; the allocator, started after the slab, takes them over the same way [inf].

## The top-level entries

- **Linux** creates every top-level table entry of the vmalloc area at boot (`preallocate_vmalloc_pages`), so a new mapping never changes one and processes' tables, which copy them, need no update [read]. We create all 256 kernel entries at boot already (`docs/architecture/memory.md`).

## The plan

- **Stage 6:** a red-black tree in `lib/`, augmented by a callback; tested against a sorted array over random inserts and erases, every invariant checked after each.
- **Stage 7:** the address allocator: the free tree, lowest fit with alignment, the busy tree by address (a free of an address not handed out refused), a guard page after each range, the boot's mappings taken over.
- **Stage 8:** unmapping in the page tables, tables kept; the TLB flushed by page up to 33, whole above.
- **Stage 9:** `vmalloc`, `vzalloc` and `vfree`, pages from the buddy, 2 MiB where they fit; pages and range freed only after the flush.
- **Stage 10:** `iounmap`; failed mappings undone; a boot test of a bad `vfree`.

**What it costs:** O(log n) a request and a free, n the ranges in use; one record a range from the slab; nothing when idle [inf].
