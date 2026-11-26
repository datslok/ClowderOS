# The slab and kmalloc

Covers: `src/mm/slab.c`, `src/mm/slab.h`

The kernel's heap: `kmalloc`, `kzalloc` and `kfree`, with Linux's names and behaviour, on the buddy allocator (`docs/architecture/memory.md`). Small sizes come from slabs, blocks of 1-8 pages cut into equal slots, as Bonwick's slab, Linux's SLUB, FreeBSD's UMA and Haiku; bigger ones are blocks of the buddy's. The plan and its sources: `docs/research/MEMORY.md`. Tests: `tests/slab_test.c`, over the buddy and a buffer standing in for RAM.

## Classes

- **Linux's:** powers of two from 8 B to 8 KiB, and 96 and 192 (13 caches, `SLAB_CLASSES`). A size goes to the smallest class holding it: up to 192 B by Linux's `size_index` table, `(size - 1) / 8`, above by the size's bit width.
- **Alignment:** a power of two is aligned to its own size, 96 to 32 and 192 to 64, as Linux promises: slots sit at multiples of their size from a slab's start, and a slab of order k starts at a multiple of 2^k pages.
- **Slab sizes:** Linux's `calculate_order`, the smallest order with room for 4 × (fls(cores) + 1) slots, at most 8 pages (`SLAB_MAX_ORDER`, Linux's `slub_max_order`). For the dev PC's 16 threads: 1 page up to 128 B, 2 pages for 192 and 256, 4 for 512, 8 from 1 KiB (4 slots of 8 KiB). Linux's second rule, at most a sixteenth wasted, never changes a class's order at any core count (tested), so it is left out until caches of other sizes come.
- **Cores:** the kernel says one until phase 3 counts them; then the slabs grow to the sizes above (`ROADMAP.md`).
- **Past 8 KiB:** a block of the buddy's, page-aligned, of the smallest order holding it, as Linux's `kmalloc_large`; past `KMALLOC_MAX_SIZE` (4 MiB, the buddy's largest) `nullptr`, as the buddy refuses the order.

## Slabs

- **The first page's record** (`struct Page`, now 56 bytes under the 64-byte cap) holds the slab's: its cache, where its bytes are, its first free slot, how many slots are handed out, and which ones when there are at most 64. Its owner says `PAGE_OWNER_SLAB`; a big block's first record `PAGE_OWNER_KMALLOC`. The buddy writes a whole record as it frees or splits a block, so a block it hands out again belongs to nobody.
- **The free list** runs through the free slots themselves: each keeps the next one's address at Linux's offset, its middle rounded down to 8 bytes, so a small overflow from the slot before does not reach it. A new slab links its slots in address order.
- **One bit a slot** says it is handed out (the user's choice, Nov 26, 2026): in the record's 64 bits up to 64 slots, else in the slab's last words. Only the 8, 16 and 32 B classes have more, and give up 8, 2 and 1 slots to their bits (under 2%).
- **Slabs with a free slot** are on their cache's list, linked through their first records; a full slab is off it, and goes back on when a slot comes back. An empty slab goes back to the buddy at once; stage 2 keeps up to 5 a cache.
- **Finding a slot's slab:** a slab of order k starts at a multiple of 2^k pages, so `kfree` reads at most four records, the page's own and those at its 2-, 4- and 8-page boundaries, and takes the first slab that reaches the page. No mark on a slab's other pages, so nothing to clear when it goes back.

## Bad frees caught, always

`kfree` refuses anything `kmalloc` did not hand out, telling the setup's `badFree` (`slabBadFreeName` words it), which panics in the kernel; it frees nothing. Linux catches only a slot freed twice in a row, and the rest with debugging on.

- **`SLAB_NOT_KMALLOC`:** outside the direct map, past the array's records, a page that is not a slab's or a big block's (a page from the buddy straight, a slab already given back, a big block's other pages).
- **`SLAB_NOT_A_SLOT`:** inside a slab but not at a slot's start, or in the bits at its end; inside a big block but not at its start.
- **`SLAB_ALREADY_FREE`:** the slot's bit says free: every double free, not just the last slot freed.
- `kfree(nullptr)` and `kfree(ZERO_SIZE_PTR)` do nothing, as Linux's.

## kmalloc

- **`kmalloc(size, flags)`:** `GFP_KERNEL`, or `__GFP_ZERO` for zeroed memory (`kzalloc`); any other flag is `nullptr`. `kmalloc(0)` is `ZERO_SIZE_PTR` (address 16, unmapped, so any use faults), as Linux's; running out is `nullptr`.
- **Zeroing:** `init_on_alloc` (on by default) zeroes every slot as it is handed out, not only new slabs, as Linux's; `__GFP_ZERO` zeroes one. Cost grows with the bytes handed out.
- **`kmallocUse`** names the slab `kmalloc` uses; before it, `kmalloc` is `nullptr`.

## Cost

A request is a table lookup, a pop and a bit; a free up to four record reads, three checks, a bit and a push. A new slab costs a buddy request and a pass over its slots. Memory grows with what is in use, plus 32 bytes more a page of RAM in the per-page array (3584 KiB for QEMU's 249 MiB). Idle costs nothing. One core until phase 3; stage 2 adds per-core magazines.

## At boot

After the buddy, `memoryStartPages` starts `kmalloc` on it, a block of every class and one of 24 KiB written, read back and freed, and every slab back: `boot: slab: 13 classes, 8 B to 8192 B, slabs of up to 8 pages; kmalloc checked`. A double `kfree` panics: `bad kfree of ffff80000fe4e000: already free` (`boot-double-kfree-test`).
