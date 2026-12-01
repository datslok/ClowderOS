# Memory

Covers: `src/lib/memory.c`, `src/lib/memory.h`, `src/mm/`, `src/arch/paging.h`, `src/arch/sections.h`, `src/init/memory.c`, `src/init/memory.h`

How the kernel handles memory. So far: the four functions every C compiler expects, the early allocator, the kernel's own page tables (the direct map, the kernel's image, the screen), which it runs on, the per-page array and the buddy allocator. Why each choice: `docs/research/MEMORY.md`.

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

`mm/layout.h`, as Asterinas lays out the kernel's half (4-level paging):

| Area | Start | Size |
|---|---|---|
| The direct map: physical `p` at `DIRECT_MAP_START + p` | `ffff800000000000` | 64 TiB |
| vmalloc: device memory now (the screen); scattered pages made contiguous later | `ffffc00000000000` | 32 TiB |
| The per-page array | `ffffe00000000000` | 1 TiB |
| The kernel (`KERNEL_VIRTUAL_BASE`, the Makefile) | `ffffffff80000000` | 2 GiB |

## Page tables

`mm/page_table.c` builds and reads x86-64's 4-level tables; the entry bits are in `arch/paging.h` (Intel SDM vol. 3, 4.5). Tests: `tests/page_table_test.c`, on fake physical pages (`tests/page_table_helpers.c`).

- **Where tables come from:** a `struct PageTableMemory`: a zeroed page and its physical address, where the kernel reaches a physical page, and a table given back (none at boot). At boot the early allocator and the loader's direct map, from the buddy once it is up (`KernelMemory.tables`); in the tests a buffer that stops the test when asked to reach a page that is not one of its tables (a huge page followed as a table) or a freed one.
- **Mapping:** `pageTableMap(memory, root, virtual, physical, size, flags, largestPage)` takes, piece by piece, the largest page (1 GiB, 2 MiB, 4 KiB) up to `largestPage` that both addresses' alignment and the size left allow. Leaves get the caller's bits plus present, accessed and dirty (so the CPU never writes them, as Linux's kernel mappings); tables above them are present and writable only, so the leaf alone decides.
- **Refused:** `-EINVAL` for addresses or sizes not page-aligned, ranges not canonical or wrapping, physical addresses past 52 bits, flags holding address or huge bits, a bad largest page; `-EEXIST` over a mapped page or inside a huge one; `-ENOMEM` from the memory. On an error the pages mapped before it stay mapped.
- **One page repeated:** `pageTableMapRepeated` maps a range of any size to one 4 KiB page, read-only (writable is `-EINVAL`): whole aligned 2 MiB and 1 GiB pieces point to one shared table a level, made on first use, so it costs at most two tables beyond those above. Entries to a shared table carry `PAGE_SHARED_TABLE` (bit 9, left to software), which code freeing tables must respect; every entry of one is present, so mapping below it is `-EEXIST`. For the per-page array's gaps.
- **Unmapping:** `pageTableUnmap` clears every page in a range, holes skipped; the tables stay, as Linux's `vunmap`, until a huge page replaces an empty one (`vmalloc.md`). A range cutting a huge page or reaching a shared table is `-EINVAL`, checked whole first, so nothing changes. The TLB flush: `vmalloc.md`.
- **Reading:** `pageTableTranslate` walks to the leaf: the physical address, the page's size, its bits (a huge page's bit 12 is a flag, PAT, not address).

## The direct map

`mm/direct_map.c` maps RAM only, as Linux: usable memory, the loader's reclaimable memory, the kernel and its modules. Not ACPI's tables, the framebuffer or other device memory: a hole may be device memory, and one page under two memory types is undefined. ACPI's tables get their own mapping with the device memory (phase 3). Tests: `tests/direct_map_test.c`.

- **Joined:** touching RAM regions of different types are joined first, so a 1 GiB page may span them; each run is cut inward to whole pages.
- **Bits:** writable, global, never executable.
- **Pages:** up to 1 GiB when the CPU has them (`cpuHas(CPU_1G_PAGES)`, CPUID 0x80000001 EDX bit 26, in `arch/cpu.h`), else 2 MiB. QEMU's default CPU has no 1 GiB pages, so `boot-test` runs the 2 MiB path and `boot-cpu-max-test` the 1 GiB one; Zen 4 has them.
- **Limit:** RAM past 64 TiB is refused (`-ERANGE`).

## The per-page array

`mm/page_array.c` keeps one record (`struct Page`) for each 4 KiB page of RAM, page number `n` at `PAGE_ARRAY_START + n * sizeof(struct Page)`, as Linux's vmemmap and Asterinas: a lookup is a multiply and an add. Tests: `tests/page_array_test.c`.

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
- **Per-core caches** in front, for orders 0-3 (`BUDDY_CACHE_ORDERS`, Linux's `PAGE_ALLOC_COSTLY_ORDER`), as Linux's `per_cpu_pages`: one `struct BuddyCache` a core (136 bytes), with a list per pool and order, so a core's common requests never touch the shared lists. An empty list takes `max(batch >> order, 2)` blocks at once (Linux's `rmqueue_bulk`); a pool holding `high` pages or more gives its oldest `batch` back, an order at a time in turn (`free_pcppages_bulk`). Linux's numbers: batch 63, high 252, from `pcp_batch=` and `pcp_high=`. A cached block's first record says `PAGE_CACHED`: free, so a second free is `BUDDY_ALREADY_FREE`, but never merged. Each pool has its own cache, so `BUDDY_LOW` uses the low one and low pages stay out of ordinary requests. No timer drains them (Linux drains on one): a request that finds no block drains every cache and tries once more, so stranded pages cost nothing until needed. The setup names the caches and the running core; the kernel has one until phase 3, which starts the others and drains a core's cache on that core. `buddyFreePages` counts the cached pages too.
- **Reclaimers,** Linux's shrinkers at their simplest: a `struct BuddyReclaimer`, linked through itself, registered with `buddyAddReclaimer`. A request that finds no block asks each for pages back, then drains the caches (where the returned pages may land, unmerged), then tries once more; asked once a request, never in a loop. `BUDDY_NO_RECLAIM` asks none, for a reclaimer's own requests. The slab is one (`docs/architecture/slab.md`).
- **Counters** for the stats: the blocks on each list and pool (`buddyFreeBlocks`, Linux's `nr_free`; the caches' left out, as Linux's `/proc/buddyinfo` leaves out the per-cpu pages) and the pages `buddyAdd` gave each pool (`buddyManagedPages`, Linux's managed pages). One add a list change.
- **Cost:** at most 11 split or merge steps an allocation or free, a list push or pop when the cache has the order; at most 252 pages a pool a core held. Idle costs nothing. One core until phase 3, which adds the lock.

## At boot, after the switch

`memoryStartPages`, on the kernel's own tables:

- **The array:** its pages from the early allocator, aligned to their size; filled, and the record of the kernel's first page read back. It logs `boot: page array: 4096 KiB for 249 MiB of RAM, 64 B a page` in QEMU.
- **The buddy:** gets what the early allocator left, which is then closed, and the loader's reclaimable memory: on the kernel's own tables and stack, with the hand-over copied, nothing reads it again (`boot: loader memory: 49732 KiB reclaimed` in QEMU). ACPI's reclaimable memory waits for phase 3's tables. A page is taken, written and read back through the direct map, and given back, the count checked. It logs `boot: buddy: 240 MiB free, 240 MiB of it below 4 GiB; 63 pages in the cores' caches` in QEMU (the check's page filled the cache with a batch). Then Linux's own lines, without the boot prefix (`mm/memory_stats.h`, the text `/proc` will print in phase 4; tests: `tests/memory_stats_test.c`): `Memory: 246300K/255756K available (63K kernel code, 4K rwdata, 48K rodata, 0K init, 4265K bss, 9204K reserved, 0K cma-reserved)`, free counting the lists only and reserved being RAM never given to the buddy; and `/proc/buddyinfo`'s line for each pool with memory, the low pool named DMA32 and the high Normal (no DMA zone, as there are no ISA devices): `Node 0, zone    DMA32      1      1      1      2      5      7      5      4      4      6     55`. A bad free panics: `bad free of the block at fe44000, order 0: already free` (`boot-double-free-test`).

## The kernel's image

`mm/kernel_image.c` maps the kernel into its own tables, each kind of section with its own rights, as Linux's `mark_rodata_ro`: code read and execute, read-only data read, data and `.bss` read and write, all global, never writable and executable at once. The bounds come from the linker script (`arch/sections.h`), page-aligned; the physical address is the loader's base plus the offset, as Limine places the image in one piece. Pages up to 2 MiB where both addresses allow. Tests: `tests/kernel_image_test.c` (walked page by page: no page writable and executable).

- **The boot stack's guard:** one page of `.bss` is left unmapped, below the kernel's own 16 KiB boot stack (Linux's `THREAD_SIZE` on x86-64), so an overflow faults instead of writing over the data below.
- **Refused:** `-EINVAL` for bounds not page-aligned, out of order or below the base, or a guard not on a page inside the data.

## Device memory

`mm/io_map.c` maps device memory into the vmalloc area with its memory type, as Linux's `ioremap`: the screen now, MMIO and ACPI's tables in phase 3. Writable, never executable, global; the whole pages around the range, the address returned pointing at the range itself. Tests: `tests/io_map_test.c`.

- **Memory types:** Linux's PAT layout (`PAT_LAYOUT` in `arch/paging.h`): 0 WB, 1 WC, 2 UC-, 3 UC, 4 WB, 5 WP, 6 UC-, 7 WT. The four the kernel uses are slots 0-3, picked by write-through and cache-disable alone (`PAGE_TYPE_*`), so the same bits work in 4 KiB and huge pages, whose PAT bits sit in different places. The register is loaded with the switch (below).
- **Placing:** a mapping of 2 MiB or more keeps its physical address's place within 2 MiB, so huge pages fit, as Linux aligns large ioremaps; a smaller one takes the lowest free page. An unmapped guard page follows each.
- **Addresses** from the vmalloc area's allocator once the slab is up; before it, from a cursor whose mappings the area then takes over (`vmalloc.md`).
- **Refused:** `-EINVAL` for a size of 0, a wrapping range or an unknown type; `-ENOMEM` when the area is used up or the cursor has made 8 mappings. A mapping failing part way is undone.
- **`ioUnmap`** takes a mapping back, Linux's `iounmap`: unmapped, flushed, then its range freed; anything ioMap did not hand out panics (`vmalloc.md`).

## At boot

`memoryStart` (`init/memory.c`), called by `kernelMain` after the screen console, panics on any failure, as the kernel cannot run on without its tables. The boot test expects each line:

- **The early allocator** over the memory map: `boot: early allocator: N MiB above 1 MiB`.
- **The kernel's top table,** then into it, through the loader's direct map:
  - the direct map, read back at the hand-over copy's physical address (`boot: direct map: 249 MiB, pages up to 2 MiB` in QEMU);
  - the kernel's image, read back at its code, read-only data and boot stack, the guard page checked unmapped (`boot: kernel image: 64 KiB code, 48 KiB read-only, 4272 KiB data; ...`);
  - the screen, write-combining: Limine's address lies in Limine's direct map, ours holds only RAM (`boot: screen mapped: 4000 KiB write-combining at ffffc00000000000`).
- **The tables' cost:** `boot: page tables: 68 KiB, not yet switched to` in QEMU.

## The switch

`kernelMain` then moves to the kernel's own boot stack (`cpuSwitchStack`): it lies in the kernel's `.bss`, at the same address in the loader's tables and ours, while the loader's stack lies in the loader's direct map, which our tables need not hold at the same place. There `kernelMainOnOwnStack` calls `memorySwitch`, which in order:

- **Panics without no-execute or PAT,** as every entry of the tables uses the no-execute bit, reserved and faulting without it; then turns on EFER's no-execute bit.
- **Loads Linux's PAT** (`cpuLoadPat`), as FreeBSD's `pmap_init_pat`: caching off, caches and TLB emptied, the register written, emptied again, caching back on.
- **Loads the tables** (CR3), then CR0's write protection (the kernel too obeys read-only pages), then CR4's global pages, SMEP, SMAP and UMIP where the CPU has them (`cpuHas`). No page-table isolation: AMD is not affected by Meltdown.
- **Points the hand-over into the new tables:** the framebuffer's address and the direct map's offset.

It draws and logs nothing: the screen's old address lies in the loader's direct map, unmapped now, until `kernelMainOnOwnStack` moves the screen console (`consoleMoveScreen`) by the distance between the two addresses. Then `memoryLogSwitch` logs `boot: page tables: switched; no-execute, write protection, global pages on` (QEMU's default CPU; `..., SMEP, SMAP, UMIP on` with `--cpu max`). A planted skip of the console's move faults at the next line drawn: QEMU resets and closes, which the boot test reports.
