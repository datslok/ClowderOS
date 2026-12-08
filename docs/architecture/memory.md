# Memory

Covers: `src/lib/memory.c`, `src/lib/memory.h`, `src/mm/`, `src/init/memory.c`, `src/init/memory.h`

How the kernel handles memory. So far: the four functions every C compiler expects, the early allocator, the kernel's own page tables, which it runs on (`paging.md`), the per-page array and the buddy allocator. Why each choice: `docs/research/MEMORY.md`.

## memset, memcpy, memmove, memcmp

Clang and GCC call these on their own, even with `-ffreestanding -fno-builtin`: to clear or copy a large struct, for example. They have the C standard's names and meanings (`lib/memory.h`), so those calls land in the kernel's own code.

| Function | How | Why |
|---|---|---|
| `memset` | One `rep stosb` | With ERMS (Zen 4 has it), one instruction fills any size at full speed, as Linux's `memset` |
| `memcpy` | `rep movsq` for the words, `rep movsb` for the last 0-7 bytes | On Zen 3 and 4 a long `rep movsb` drops to about 4 GB/s when source and destination are a little apart within a page; Xen copies by `rep movsq` for this |
| `memmove` | Forward as `memcpy` unless the destination starts inside the source; then words, then bytes, from the end | `rep movs` is defined in order, so a forward copy is safe whenever the destination is below the source; backward `rep movs` is slow on Zen |
| `memcmp` | Words while equal, then the bytes of the word that differs | Bytes compare as `unsigned char`, as C requires |

- **no_builtin:** each function carries `[[clang::no_builtin]]`, so the compiler cannot see its loops as the call they implement and make it call itself.
- **Tests:** in the Windows test program they are renamed `kernelMemset`, `kernelMemcpy`, and so on (the Makefile's `MEMORY_RENAMES`). Windows' own serve the framework, so a bug in ours fails its test instead of breaking the test program. `tests/memory_test.c` checks every size to 256 bytes at every pair of offsets below 16, with guard bytes on each side; overlapping moves both ways; `memcmp`'s sign at every place. The expected results are built through `volatile`, so the compiler cannot turn them into calls of the code tested.

## The early allocator

`mm/early.c` hands out physical pages straight from the memory map, before the buddy allocator exists, as Linux's memblock: for our own page tables and the per-page array. Tests: `tests/early_memory_test.c`.

- **What it keeps:** the usable regions of the checked memory map (`boot/check.c`: sorted, page-aligned, not overlapping), less everything below 1 MiB (`LOWEST_USABLE_ADDRESS` in `mm/layout.h`, shared with the buddy), which is never handed out. Loader-reclaimable memory is not among them: it holds the page tables in use until ours are live.
- **What was taken:** a sorted list of ranges, at most 128 (`EARLY_MAX_TAKEN`); a range touching a neighbour joins it, so allocations next to each other take one entry.
- **Top down:** `earlyMemoryAllocate(early, size, alignment, &address)` takes whole pages at a multiple of the alignment (a power of two, at least a page), as high as they fit, scanning each usable region's gaps from the top. Memory below 4 GiB so stays for devices that need it.
- **Exact:** the pages an alignment skips stay free, and a later allocation fits in them. Nothing is ever given back.
- **Handing over:** `earlyMemoryNextFree` walks what is left, lowest first: each usable region's gaps between taken ranges. The buddy gets them, then `earlyMemoryClose` empties the allocator, so every later allocation is `-ENOMEM` and no page is owned twice.
- **Errors:** `-EINVAL` for a size of 0 or not whole pages, or a bad alignment; `-ENOMEM` when nothing fits, or when the highest fit needs a new entry and the list is full. On an error nothing is taken.
- **Page-table pages:** `earlyPageTableMemory` hands them out one at a time, zeroed through the loader's direct map, for `mm/page_table.c`.

## The layout

`mm/layout.h`, the kernel's half (4-level paging), each region at a random place each boot (KASLR, as Linux's; `docs/research/KASLR.md`). The fixed places, Asterinas's layout, are kept with `nokaslr`:

| Area | Fixed start (`nokaslr`) | Size |
|---|---|---|
| The direct map: physical `p` at `directMapStart + p` (`directMapAddress`) | `ffff800000000000` | RAM's top in whole TiB; 64 TiB fixed |
| vmalloc: device memory now (the screen); scattered pages made contiguous later | `ffffc00000000000` | 32 TiB |
| The per-page array | `ffffe00000000000` | Its records in whole TiB; 1 TiB fixed |
| The kernel, linked at `KERNEL_VIRTUAL_BASE` (the Makefile), slid by Limine a page at a time; on Zen 3 and 4 the safe return's 2 MiB, elsewhere in it (`safe-return.md`) | `ffffffff80000000` and up | 2 GiB |

- **Where they are:** `kernelLayout`, read-only after init (Linux's `page_offset_base`, `vmalloc_base`, `vmemmap_base`), `LAYOUT_FIXED` until `memoryStart` chooses, before any table maps them; so the random generator starts before memory.
- **The walk** (`layoutRandomize`, Linux's `kernel_randomize_memory`): from `ffff800000000000` to the entry area's top-level slot (`ffffff0000000000`, `docs/architecture/pti.md`), just below the kernel image's (`ffffff8000000000`), in order; the room the regions leave, less a 1 GiB step between each, shared out: each region moves by a random number of steps up to its share (room left / regions left), so the last never passes the space's end (Linux's pool leaves out the steps). Picks come through a callback: the kernel's `randomBelow`, a test's fake.
- **What it gives:** with 32 GiB of RAM, 2 GiB short of 93 TiB of room (the log, rounding down, says 92), about 31,000 places a region (15 bits); 1 GiB steps keep 1 GiB pages possible in the direct map. The boot log says the room, not the places, as Linux keeps them out of its log, on the direct map's line: a line of its own pushed the first lines off `boot-screen-large-test`'s 45 rows.
- **Cost:** a physical-to-virtual step reads `kernelLayout` instead of a constant, Linux's cost too; nothing at idle.

Tests: `tests/layout_test.c` (the fixed layout, sizes, the lowest and highest picks, Linux's shares, 5,000 random layouts against the rules), `tests/direct_map_test.c` (a moved start, RAM's top), `boot-exec-vmalloc-test` (vmalloc moved) and `boot-nokaslr-test`.

## The per-page array

`mm/page_array.c` keeps one record (`struct Page`) for each 4 KiB page of RAM, page number `n` at the layout's `pageArrayStart + n * sizeof(struct Page)`, as Linux's vmemmap and Asterinas: a lookup is a multiply and an add. Tests: `tests/page_array_test.c`.

- **The record:** 64 bytes, at its 64-byte cap (a `static_assert`): the free lists' two links (full pointers, the user's choice), the state and a block's order; a block's owner and a slab's fields (`docs/architecture/slab.md`).
- **Only RAM's blocks mapped:** the RAM kinds are the direct map's (`directMapHolds`); touching regions are one run (`directMapNextRun`, shared with the direct map). Each run is widened to whole 4 MiB blocks (`PAGE_BLOCK_PAGES`, the buddy's largest), so any block's buddy has a mapped record and the buddy needs no range check. The array's own pages grow with RAM alone (at most 48 KiB more a run).
- **Gaps one zero page:** between runs, and below the first, every array page shows one zeroed page, read-only (`pageTableMapRepeated`), whose records say `PAGE_ABSENT`. So any record below `pageArrayRecords` (the end of the last run's last block) can be read, and the buddy checks a free with one bound; past it nothing is mapped. QEMU's map needs one zero page and a few tables; a 64 GiB gap costs a handful (tested).
- **2 MiB pages** where a run's records fill an aligned 2 MiB piece, as Linux's huge vmemmap, for fewer TLB misses; else 4 KiB pages, and 4 KiB ones when memory cannot give a 2 MiB piece. Writable, global, never executable; RAM past the direct map's 64 TiB is refused (`-ERANGE`).
- **States:** `PAGE_RESERVED` for each whole page of RAM; `PAGE_ABSENT` (zero) for the holes' records in the same blocks. Runs sharing a block or an array page map and clear it once, so a later run keeps the records before it. The buddy adds `PAGE_FREE`, `PAGE_USED` and `PAGE_INSIDE` (below).

## The buddy allocator

`mm/buddy.c` hands out physical memory in blocks of 2^order pages, orders 0-10 (4 KiB to 4 MiB), as Linux, FreeBSD, Asterinas and Haiku. Tests: `tests/buddy_test.c`, over a made-up memory map with the array in a buffer.

- **Free lists:** one per order and pool, doubly linked through the blocks' first records. Only a free block's first record says `PAGE_FREE`, with its order, as Linux's `PageBuddy`; a handed-out block's says `PAGE_USED`; every other page of the buddy's is `PAGE_INSIDE`, set as memory is added and as a merge swallows a block's first page.
- **Allocating** takes the first block of the smallest order that has one and splits it down, freeing the upper halves; the block handed out is marked `PAGE_USED`. The most recently freed block goes out first, likeliest in the caches.
- **Freeing** merges with the buddy (the block's page number with the order's bit flipped) while it is a free block of the same order, up to 4 MiB. A hole's record is absent and a reserved page's is reserved, so nothing merges across them.
- **Two pools, no zones:** memory below 4 GiB (`BUDDY_LOW_END`) is handed out last and is the only memory `BUDDY_LOW` gets, for devices that address 32 bits (Managarm's choice; Linux's `GFP_DMA32`). No block straddles 4 GiB, a multiple of 4 MiB.
- **Adding memory:** `buddyAdd` cuts a range into the largest blocks its pages' alignment allows, each freed and merged; nothing below 1 MiB. `buddyFreeTablePage` hands an early table (reserved) over so, as Linux's `free_reserved_page`.
- **Bad frees caught, always:** a free must name a block's first page, `PAGE_USED`, with the order it was handed out with, at a multiple of its size, below `records`. Anything else goes to the setup's `badFree` with the reason (`BUDDY_ALREADY_FREE`, `BUDDY_INSIDE_A_BLOCK`, `BUDDY_WRONG_ORDER`, `BUDDY_MISALIGNED`, `BUDDY_NOT_RAM`, `BUDDY_RESERVED`, `BUDDY_BAD_ORDER`; `buddyBadFreeName` words it) and frees nothing, as Haiku and Asterinas refuse them; the kernel panics. A few compares a free.
- **Zeroing:** `BUDDY_ZERO` zeroes one block (Linux's `__GFP_ZERO`); `zeroEverything` every block, the kernel's set by `init_on_alloc` (Linux's name, on by default; Linux measured "<1%, some synthetic up to 7%"), so no page carries its last owner's data. Through the setup's `reach`: the direct map, a buffer in the tests. Cost grows with the bytes handed out.
- **Refused:** `-EINVAL` for an order past 10 or an unknown flag; `-ENOMEM` when no block is free, taking nothing.
- **Per-core caches** in front, for orders 0-3 (`BUDDY_CACHE_ORDERS`, Linux's `PAGE_ALLOC_COSTLY_ORDER`), as Linux's `per_cpu_pages`: one `struct BuddyCache` a core (140 bytes), with a list per pool and order, so a core's common requests never touch the shared lists. An empty list takes `max(batch >> order, 2)` blocks at once (Linux's `rmqueue_bulk`); a pool holding `high` pages or more gives its oldest `batch` back, an order at a time in turn (`free_pcppages_bulk`). The sizes are Linux's for each pool as a zone, set again as RAM is added (`buddyAdd`, as Linux's `setup_per_zone_wmarks` on memory added): batch `zone_batchsize`, a 4096th of the pool, at most 64 pages, rounded down to 2^k - 1 (63 from 1 GiB); high Linux's `high_min`, the pool's low watermark over the cores that run, at least 4 batches. The watermark is Linux's: `min_free_kbytes = sqrt(16 x KiB)` of all pools, 128 KiB to 256 MiB, split over the pools by size, plus the larger of a quarter of it and a thousandth of the pool. Linux then tunes each core's mark up to an eighth of the pool while it is busy; that comes with reclaim (phase 5). `pcp_batch=` and `pcp_high=` set them instead; 0, the default, keeps Linux's. Logged once the loader's memory is in: `page caches: a core holds up to 620 pages below 4 GiB, 4 above, moved 15 and 1 at a time; over 1 core` in QEMU's 256 MiB, 155 over 4 cores; about 470 and 780 on 8 GiB over 4. A cached block's first record says `PAGE_CACHED`: free, so a second free is `BUDDY_ALREADY_FREE`, but never merged. Each pool has its own cache, so `BUDDY_LOW` uses the low one and low pages stay out of ordinary requests. No timer drains them (Linux drains on one): a request that finds no block drains every cache and tries once more, so stranded pages cost nothing until needed. The setup names the caches and the running core; the kernel gives one to every core counted (`docs/architecture/smp.md`). `buddyFreePages` counts the cached pages too.
- **Reclaimers,** Linux's shrinkers at their simplest: a `struct BuddyReclaimer`, linked through itself, registered with `buddyAddReclaimer`. A request that finds no block asks each for pages back, then drains the caches (where the returned pages may land, unmerged), then tries once more; asked once a request, never in a loop. `BUDDY_NO_RECLAIM` asks none, for a reclaimer's own requests. The slab is one (`docs/architecture/slab.md`); the vmalloc area's purge another, giving back the pages of freed buffers waiting for their flush (`docs/architecture/vmalloc.md`).
- **Counters** for the stats: the blocks on each list and pool (`buddyFreeBlocks`, Linux's `nr_free`; the caches' left out, as Linux's `/proc/buddyinfo` leaves out the per-cpu pages) and the pages `buddyAdd` gave each pool (`buddyManagedPages`, Linux's managed pages). One add a list change. A reader taking several counts holds the shared lock with interrupts off (`buddyStatsBegin`, `buddyStatsEnd`), so they agree, as Linux holds `zone->lock` for `/proc/buddyinfo`: the serial command `memory` (`memoryLogStats`).
- **Cost:** at most 11 split or merge steps an allocation or free, a list push or pop when the cache has the order; at most the high mark a pool a core held, a share of the low watermark: together the cores hold no more than it, so their caches never start reclaim early. Idle costs nothing.
- **Locks,** as Linux's since 5.19: the shared lists and counts under `lock` (Linux's `zone->lock`), and each cache under its own, taken first when both are. A cache's lock is uncontended but when another core drains it as memory runs out, so its line stays in its core's cache; a batch moves under one hold of the shared lock. Both with interrupts off. A free claims its block with one compare-exchange from `PAGE_USED`, so of two cores freeing one block at once the second is refused. Tests: `tests/buddy_cores_test.c`, on threads, with RAM small enough that cores run out and drain one another's caches.

## At boot, after the switch

`memoryStartPages`, on the kernel's own tables:

- **The array:** its pages from the early allocator, aligned to their size; filled, and the record of the kernel's first page read back. It logs `boot: page array: 4096 KiB for 249 MiB of RAM, 64 B a page` in QEMU.
- **The buddy:** gets what the early allocator left, which is then closed, and the loader's reclaimable memory: on the kernel's own tables and stack, with the hand-over copied, nothing reads it again (`boot: loader memory: 49732 KiB reclaimed` in QEMU), by `memoryReclaimLoader` once the other cores are woken or sent INIT (`docs/architecture/smp.md`), after the clock and the APIC start; no core runs in it. ACPI's reclaimable memory waits for phase 3's tables. A page is taken, written and read back through the direct map, and given back, the count checked. It logs `boot: buddy: 240 MiB free, 240 MiB of it below 4 GiB; 63 pages in the cores' caches` in QEMU (the check's page filled the cache with a batch). Then Linux's own lines, without the boot prefix (`mm/memory_stats.h`, the text `/proc` will print in phase 4; tests: `tests/memory_stats_test.c`): `Memory: 246300K/255756K available (63K kernel code, 4K rwdata, 48K rodata, 0K init, 4265K bss, 9204K reserved, 0K cma-reserved)`, free counting the lists only and reserved being RAM never given to the buddy; and `/proc/buddyinfo`'s line for each pool with memory, the low pool named DMA32 and the high Normal (no DMA zone, as there are no ISA devices): `Node 0, zone    DMA32      1      1      1      2      5      7      5      4      4      6     55`. A bad free panics: `bad free of the block at fe44000, order 0: already free` (`boot-double-free-test`).
- **Table pages from the buddy** once it is up: `tables` from either pool, `lowTables` below 4 GiB, for a table a 32-bit CR3 names (the trampoline's, `docs/architecture/smp.md`). `memoryWriteProtect` takes the write right from a range of the kernel's pages and flushes the TLB: the data read-only after init, the trampoline's code page. The table pages held are counted atomically, as address spaces make and free tables on every core.
- **User memory:** `userPages`, zeroed pages from the buddy, not counted as tables; `spaces`, address spaces over them, `tables` and the kernel's root (`address-spaces.md`).

## At boot

`memoryStart` (`init/memory.c`), called by `kernelMain` after the screen console, panics on any failure, as the kernel cannot run on without its tables. The boot test expects each line:

- **The early allocator** over the memory map: `boot: early allocator: N MiB above 1 MiB`.
- **The kernel's top table,** then into it, through the loader's direct map:
  - the direct map, read back at the hand-over copy's physical address (`boot: direct map: 249 MiB, pages up to 2 MiB` in QEMU);
  - the kernel's image, read back at its code, read-only data and boot stack, the guard page checked unmapped (`boot: kernel image: 64 KiB code, 48 KiB read-only, 4272 KiB data; ...`);
  - the screen, write-combining: Limine's address lies in Limine's direct map, ours holds only RAM (`boot: screen mapped: 4000 KiB write-combining at ffffc00000000000`).
- **The tables' cost:** `boot: page tables: 68 KiB, not yet switched to` in QEMU.

