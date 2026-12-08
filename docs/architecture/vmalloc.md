# The vmalloc area

Covers: `src/mm/vmalloc_area.c`, `src/mm/vmalloc_area.h`, `src/mm/tlb.c`, `src/mm/tlb.h`, `src/mm/vmalloc.c`, `src/mm/vmalloc.h`

The vmalloc area is 32 TiB of kernel addresses at `ffffc00000000000` (`memory.md`) for mappings outside the direct map: device memory now, buffers of scattered pages and kernel stacks later. `vmalloc_area.c` hands its addresses out and takes them back, as Linux's vmap areas; `vmalloc.c` maps pages there. Why this design and not vmem's lists: `docs/research/VMALLOC.md`. Tests: `tests/vmalloc_area_test.c`.

## Two trees

- **Free ranges** sit in a red-black tree by address (`rbtree.md`), each node keeping the largest free range in its subtree (`largestBelow`), Linux's `subtree_max_size`. Free ranges never touch: a range coming back is merged with its neighbours.
- **Ranges handed out** sit in a second tree by address, so a free is checked to be the start of one; anything else goes to `badFree`, which panics in the kernel.
- **One record a range** (`struct VmallocRange`, 64 bytes, `kmalloc`'s 64-byte class: a waiting range's list link shares the place of `largestBelow`, which the busy tree never uses), from the setup's allocator: `kmalloc` in the kernel. A range wholly used moves its record from one tree to the other; shrinking one changes it in place; a split in the middle takes a second record. The records are had before the lock, as Linux's `preload_this_cpu_lock`: a walk under the lock finds the range and the records it needs, and when the spares had fall short the lock is left, the records got, and the walk made again. So running out leaves the area as it was, and no allocation, nor the buddy's reclaim inside it, ever runs under the lock.

## Freed ranges wait

A range freed by `vfree` or `ioUnmap` is unmapped at once, then waits on the area's list with what it held, as Linux's lazy purge (`docs/research/TLB.md`). A purge flushes every core once over the span of all waiting ranges, and only then each owner gives back what it held (`giveBack`: vmalloc's pages and page list; a device's mapping holds none) and the ranges come back free. Unlike Linux, which gives the pages back at once and makes only the addresses wait, nothing of a range is reused before the flush.

- **When:** a free that takes the waiting pages past `waitingMost` (Linux's `lazy_max_pages`, `fls(cores) × 32 MiB` of pages: 8,192 on one core, 24,576 on four, 40,960 on 16); a request finding no addresses, which purges and walks once more (Linux's `reclaim_and_purge_vmap_areas`); and the buddy out of blocks, whose reclaimer the purge is, as the slab's drain is (`memory.md`, "Reclaimers").
- **A purge that cannot flush** (`tlbTryFlushKernelRange`, interrupts off with other cores online and no INVLPGB) puts the whole list back and gives back nothing; the next purge with interrupts on takes it. So a free never flushes itself and allocates nothing.
- **In an interrupt handler,** with interrupts off, `vfree` and `ioUnmap` only unmap and queue: the area's lock shuts interrupts out, the tables change by compare-exchange, and a purge past the cap there either cannot flush and waits, or, alone or with INVLPGB, gives back through the slab and the buddy, whose locks shut interrupts out too. So none of Linux's `vfree_atomic` deferral is needed. At boot, once every core runs, each other core frees a buffer in its call-function interrupt's handler; a purge with interrupts off must leave them waiting (without INVLPGB), one with them on gives them back: `boot: vmalloc: 3 buffers freed in the other cores' interrupt handlers waited, then one purge gave them back` (planted: a free flushing at once panics as unreached; a purge ignoring a failed flush is caught).
- **Counted:** `waitingPages` (guard pages not counted) and `waitingRanges`. A waiting range stays in the busy tree, claimed, so a second free of it is refused.
- **Cost:** a free costs a link; a purge one flush on every core for all the ranges waiting, then O(log n) each.

## Finding a range

- **The lowest fit,** Linux's `find_vmap_lowest_match`: one walk down, left while the left subtree holds a range sure to fit, else this range if it fits, else right. O(log n).
- **Alignment and phase:** an address at `phase` modulo `align`, both page multiples. `io_map.c` uses it to keep a large device mapping's place within 2 MiB, so huge pages fit.
- **Sure to fit** means `size + align - a page`: Linux pads by `align - 1`, but every start here is a page multiple. A lower range that fits only by where it starts may be passed over, as Linux's.
- **A guard page** after every range, always, as Linux's (its `VM_NO_GUARD` is marked dangerous): running off the end faults. Sizes are rounded up to pages, and a release returns the size without the guard.

## Before the slab

The boot maps the screen before `kmalloc` exists, so `io_map.c` (`mm/io_map.h`) places its first mappings with a cursor that only moves up, recording each (at most `IO_MAP_EARLY_MOST`, 8). `ioMapUseArea` hands them to the area with `vmallocAreaTake`, Linux's `vm_area_register_early`, and the buddy's table pages with them; from then on every device mapping comes from the area.

- **At boot** (`init/memory.c`), right after the slab: `boot: vmalloc area: 32 TiB, 1 mapping of the boot's taken over, 4004 KiB in use` in QEMU (the screen's 4000 KiB and its guard), checked first with a 2 MiB range, aligned, reserved and released.
- **A mapping that fails part way** is unmapped and flushed, then its range given back; on the cursor, its record dropped and the cursor back past the mapping before.
- **`ioUnmap`**, Linux's `iounmap`: the mapping at an address in its first page unmapped, and its range waiting for the purge, as `vfree`'s; no page goes to the buddy, as device memory was never its. On the cursor, before the area, one core runs: the flush is at once. Ranges from `ioMap` and those taken over carry `use` `VMALLOC_USE_IO`, so `ioUnmap` and `vfree` each refuse the other's. Anything else goes to `badUnmap`: `bad ioUnmap of <address>: not a mapping ioMap handed out`; `nullptr` is ignored, as Linux's. On the cursor, the record is dropped (the area never takes it), the last one moving the cursor back.
- **At boot,** checked after vmalloc: the screen's first page mapped a second time, write-combining as the first, then taken back: unmapped, waiting, and after a purge its range free. Logs `boot: ioUnmap: a second mapping of the screen's page taken back, checked`.

## The TLB flush

`mm/tlb.c` flushes after kernel mappings change, on every core, as Linux's `flush_tlb_kernel_range`: one `invlpg` a page up to `TLB_SINGLE_PAGE_FLUSH_CEILING`, 33 pages, the whole TLB above (Linux's reasons: `docs/research/VMALLOC.md`). A huge page counts as its 4 KiB pages, so one takes a whole flush. A core may hold an entry for any mapped address, used or not, so every core flushes (research: `docs/research/TLB.md`). The instructions and the call come through `struct TlbOps` (`cpuInvalidatePage` and `cpuFlushAllTlb`, or INVPCID, for this core, `cpuInvlpgb` and `cpuTlbsync` for every core, in the kernel), so the tests count them. Preemption is off throughout, as Linux's, so no thread moves to a core its flush left out. With page-table isolation and PCID a page's flush also marks the core's other slots (`pcid.md`). Tests: `tests/tlb_test.c`.

- **Without INVLPGB:** this core flushes, then `smpCallOthers` (`docs/architecture/stop.md`) has every other online core flush the same pages, or all, and waits. Alone, nothing is asked, interrupts on or off.
- **With AMD's INVLPGB** (CPUID `0x80000008` EBX bit 3): broadcasts of at most CPUID's count plus one pages (EDX[15:0]), each 4 KiB steps with the address, global entries and ASID 0 (FreeBSD's flags), or one of everything past the ceiling; then TLBSYNC. Never on Zen 2 (Linux's: its CPUID is misreported); TLBSYNC twice on Zen 5 without erratum 1718's microcode fix (CPUID `0x80000021` EAX bit 4). No interrupt, so it works with interrupts off too. The INVLPGBs and their TLBSYNC must stay on one core: phase 4's scheduler may not move a thread in between. Untested on hardware; QEMU does not offer it.
- **Others not reached:** a flush with interrupts off, other cores online and no INVLPGB cannot ask them; the kernel panics: `a TLB flush of <start>, <size> bytes, could not reach the other cores: interrupts are off`. `tlbTryFlushKernelRange` says so instead, for callers that can wait.
- **A core coming online** sets its online bit, then a fence, then flushes its whole TLB (`smp/wake.c`): a flush that read the online cores before the bit changed the tables before this flush.
- **At boot,** both kinds checked: a page is mapped and read, so the TLB holds it, then remapped to another and flushed, once by itself and once in a 34-page range; the read must see the new page, as the TLB (QEMU's too) keeps the old entry until flushed. Logs `boot: TLB: flushed a page at a time up to 33 pages, whole above; both checked`, then how flushes reach the others: `boot: TLB: flushes reach the other cores by the call-function interrupt`, or `by INVLPGB, 8 pages at most each`. With either flush left out, the kernel panics (planted).
- **Once every core runs,** the same check with every core reading the page before and after (`memoryCheckCoresFlush`, interrupts on for its span): `boot: TLB: a remapped page seen anew on 4 cores after a flush of one page, and of all`, else `the TLB kept a page's old entry on 3 cores after a flush of 1 page` (planted: the others not asked, or asked to flush nothing).

## vmalloc

`mm/vmalloc.c`: `vmalloc`, `vzalloc` and `vfree`, Linux's names, for memory contiguous in the area made of pages from the buddy that need not be. Writable, never executable, global (Linux's `PAGE_KERNEL`). Tests: `tests/vmalloc_test.c`.

- **2 MiB pages where they fit:** each whole 2 MiB piece is one 2 MiB block mapped as a huge page, the buffer then 2 MiB-aligned; the rest are 4 KiB pages. Without a 2 MiB block, the whole buffer is made again of 4 KiB pages, Linux's fallback. Linux maps huge only for callers who ask (`VM_ALLOW_HUGE_VMAP`); nothing of ours expects small pages, so every buffer gets them. Unlike Linux, the tail is not rounded up to 2 MiB.
- **A huge page over an empty table:** a freed buffer's tables stay, so a later 2 MiB piece may find a 4 KiB-page table in its slot. As Linux's `vmap_try_huge_pmd`, `pageTableUnhookEmptyTable` detaches it, a flush of the whole TLB drops it from the paging-structure caches, and only then is it freed (Linux's one `invlpg` reaches only the loaded PCID's caches, Intel's SDM, 4.10.4.1: `pcid.md`), through `PageTableMemory.free` to `buddyFreeTablePage`. Unlike Linux, the table is checked empty first (512 reads, only here); a page still mapped is `-EEXIST`, and the request fails. Found by the stress test, which before this failed with half the RAM free.
- **The page list,** Linux's `vm_struct.pages`: a block an entry, 8 bytes, its order in the low bits; from `kmalloc`, held by the range's record (`owner`, with `use` saying it is vmalloc's).
- **vfree:** unmaps and leaves the buffer waiting ("Freed ranges wait"); after the purge's flush `vmallocGiveBack` gives back the pages and the list, then the range comes back, as Managarm; Linux gives the pages back before its flush. A free of anything else, a range of another use or one already waiting included, goes to `badFree`: `bad vfree of <address>: not a buffer vmalloc handed out`. `nullptr` is ignored, as Linux's.
- **Running out** of lists, pages, addresses or table pages returns `nullptr`, with everything taken given back; a mapping failing part way is unmapped and flushed first, at once. Pages and addresses waiting are purged before a request fails.
- **Interrupts off with other cores online:** a huge page over an empty table, or a mapping failing part way, must flush at once and panics if it cannot reach them (Linux's `vmalloc` may sleep, so never runs there).
- **At boot,** checked: a zeroed buffer of 2 MiB and a page lies in a huge page and a small one, holds what is written, and freed waits with its 513 pages, which a purge gives back with its range (the tables made stay; the boot counts the ones held). Logs `boot: vmalloc: 2 MiB pages where they fit, 4 KiB the rest; vzalloc, vfree and the purge checked; freed ranges wait for up to 8192 pages` (planted: a purge giving back nothing).

## Refused

- `-EINVAL`: an area not page-aligned, empty or wrapping; a size of 0; an alignment not a power of two of at least a page; a phase not a page multiple or not below the alignment; a take outside the area or not page-aligned.
- `-ENOMEM`: no room, or no record. `-EBUSY`: a take over anything not free.

## Cost

O(log n) a request, a take and a release, n the ranges; one record a range; nothing runs when idle.

## Many cores

- **The area's trees and waiting list** are under one lock (Linux's `vmap_area_lock` and `free_vmap_area_lock` in one), with interrupts off, held for one function's walk, never while a range is mapped or flushed. Its records come from `kmalloc` before it; a bad free is told outside it. A purge takes the whole list, so frees meanwhile wait for the next.
- **Owners** say what a range holds with `vmallocAreaSetUse`; `vfree` and `ioUnmap` first claim the range (`vmallocAreaClaim`, Linux's `find_unlink_vmap_area`), which marks it claimed, its use and owner kept for the purge, so of two cores freeing one buffer at once the second is refused before anything is unmapped twice.
- **The tables** need no lock: ranges differ, and a missing table is hooked in by compare-exchange (`paging.md`).
- Tests: `tests/vmalloc_area_cores_test.c`, on threads.
