# Page faults in user memory: regions, pages on first touch, the stack's growth

What a page fault in a program's memory does, and what a space must know for it: which ranges are the program's memory (Linux's VMAs), with what rights. Read in Linux v6.12's source and in FreeBSD, Haiku, Asterinas and Managarm (Dec 6, 2026). [read] marks what was seen in source or docs, [inf] what is inferred.

## Linux v6.12

- **Regions:** each `vm_area_struct` is a range `[vm_start, vm_end)` with its flags (`VM_READ` 0x1, `VM_WRITE` 0x2, `VM_EXEC` 0x4, `VM_GROWSDOWN` 0x100), kept in the mm's maple tree. `find_vma(mm, addr)` returns the region holding addr "or the next VMA" above it [read, `mm/mmap.c`].
- **The maple tree** replaced the red-black tree in 6.1 (commit 524e00b36e8c): range nodes of 16 slots (256 bytes, "a multiple of popular cache line sizes"), gap-tracking nodes of 10 (240 bytes) [read, `include/linux/maple_tree.h`]. Its aim was "mainly ... to reduce mmap_lock contention": red-black trees "do not support ranges well, they are difficult to handle in a lockless manner", and need a linked list beside them for walks [read, merge 27bc50fc9064, [LWN 845507](https://lwn.net/Articles/845507/)]. Speed on its own: "some microbenchmarks show a performance increase, and some (a smaller number) a decrease"; a kernel build "similar" [read, LWN].
- **The fault (`do_user_addr_fault`, `arch/x86/mm/fault.c`):** reserved bits and SMAP refusals oops first; then interrupts on, a lookup, `access_error` (protection keys, then the region's rights against the access), `handle_mm_fault`. No region, or rights refused: SIGSEGV, `SEGV_MAPERR` or `SEGV_ACCERR` [read].
- **Per-region locks (6.4, commit 0b6cc04f3db3):** user faults first look the region up under RCU and lock only it (`lock_vma_under_rcu`), falling back to the mm's lock. Gains: "~75% of SPF benefits"; Android app launches "up to 20%" faster; page-fault test +21.9% faults/s at 128 threads, +16.4% at 48, but -9.5% at 4 [read, [list post](https://lists.infradead.org/pipermail/linux-arm-kernel/2023-February/811876.html)].
- **The lock (`lock_mm_and_find_vma`, `mm/memory.c`):** `mmap_lock` read-held for the lookup. Only below a `VM_GROWSDOWN` region does it drop it, take it for writing, look up again (the regions may have changed), expand, and downgrade; 6.12 has no upgrade in place ("We don't have this operation yet") [read].
- **The stack's growth (`expand_downwards`, `acct_stack_growth`, `mm/mmap.c`):** refused below `mmap_min_addr`, within `stack_guard_gap` (256 pages, 1 MiB, the `stack_guard_gap=` parameter) of an accessible region below that does not grow down, and past `RLIMIT_STACK` (8 MiB by default), after `RLIMIT_AS` and before the overcommit check [read].
- **Anonymous pages (`do_anonymous_page`):** a read maps the shared zero page, read-only; a write maps a new zeroed page. A later write to the zero page allocates a zeroed page, no copy (`wp_page_copy`) [read].
- **Merging:** a new range joins its neighbour when flags, file, policy and offsets agree (`vma_merge_new_range`, `mm/vma.c`) [read].
- **How many:** at most `DEFAULT_MAX_MAP_COUNT` 65,530 a process; Fedora raised it to 1,048,576 as Proton games (DayZ, Hogwarts Legacy, CS2) hit it [read, [Fedora](https://fedoraproject.org/wiki/Changes/IncreaseVmMaxMapCount)].

## Others

- **FreeBSD:** a top-down splay tree, threaded, each node keeping the largest free gap below (`max_free`) [read, `sys/vm/vm_map.c`]; an sx (sleeping reader-writer) lock per user map. `MAP_STACK` reserves the stack's whole size as a guard entry, so growth (`vm_map_growstack`) never searches; one guard page (`security.bsd.stack_guard_page`); a failed lock upgrade retries from a read lock, as Linux [read].
- **Haiku:** areas in an AVL tree per space, under an `rw_lock`; a fault reserves pages before locking. Stacks do not grow: fixed areas filled on first touch [read].
- **Asterinas:** mappings in an interval set over a `BTreeMap`, under a `RwMutex`; anonymous pages allocated on any fault, read or write, no zero page; the stack is 8 MiB mapped up front, never grown [read].
- **Managarm:** mappings and holes in two red-black trees; the fault looks up under a spinlock with interrupts off, then checks rights outside it [read].

## The plan for ClowderOS

Linux's behaviour, as programs see it: regions with Linux's flags, `find_vma`'s answer, the zero page on reads, the stack grown under Linux's limits and gap, Linux's signals and codes. Three stages (`ROADMAP.md`):

- **Regions** in our augmented red-black tree (`docs/architecture/rbtree.md`), one record a region, kept in the space and freed with it. A lookup and an insert cost O(log n), n the regions. Exec records its segments (a `PROT_NONE` one too, as Linux maps it) and its stack.
- **The fault:** the lookup, `access_error`, a page mapped; exec then maps only the pages holding its bytes.
- **The lock:** `mmap_lock` as a sleeping reader-writer lock, the fault run with interrupts on.

**Why the red-black tree first:** the maple tree's gain is lookups without the lock (RCU, per-region locks), and the gains above come with many threads in one space. We have neither RCU nor threads sharing a space yet; the tree sits behind the space's functions, so the maple tree replaces it as its own roadmap item, not a shortcut kept [inf]. The largest gap below each node, for mmap's search, and the region limit come with `mmap`.

Sources saved during the research: Linux v6.12's `mm/mmap.c`, `mm/memory.c`, `mm/vma.c`, `include/linux/maple_tree.h`, `arch/x86/mm/fault.c`; FreeBSD's `sys/vm/vm_map.c`; Haiku's `VMUserAddressSpace`; Asterinas's `vmar`; Managarm's `thor-internal/address-space.hpp`.
