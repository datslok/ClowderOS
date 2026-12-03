# The slab and kmalloc

Covers: `src/mm/slab.c`, `src/mm/slab.h`

The kernel's heap: `kmalloc`, `kzalloc` and `kfree`, with Linux's names and behaviour, on the buddy allocator (`docs/architecture/memory.md`). Small sizes come from slabs, blocks of 1-8 pages cut into equal slots, as Bonwick's slab, Linux's SLUB, FreeBSD's UMA and Haiku; bigger ones are blocks of the buddy's. The plan and its sources: `docs/research/MEMORY.md`. Tests: `tests/slab_test.c`, over the buddy and a buffer standing in for RAM.

## Classes

- **Linux's:** powers of two from 8 B to 8 KiB, and 96 and 192 (13 caches, `SLAB_CLASSES`). A size goes to the smallest class holding it: up to 192 B by Linux's `size_index` table, `(size - 1) / 8`, above by the size's bit width.
- **Alignment:** a power of two is aligned to its own size, 96 to 32 and 192 to 64, as Linux promises: slots sit at multiples of their size from a slab's start, and a slab of order k starts at a multiple of 2^k pages.
- **Slab sizes:** Linux's `calculate_order`, the smallest order with room for 4 × (fls(cores) + 1) slots, at most 8 pages (`SLAB_MAX_ORDER`, Linux's `slub_max_order`). For the dev PC's 16 threads: 1 page up to 128 B, 2 pages for 192 and 256, 4 for 512, 8 from 1 KiB (4 slots of 8 KiB). Linux's second rule, at most a sixteenth wasted, never changes a class's order at any core count (tested), so it is left out until caches of other sizes come.
- **Cores:** the cores counted (`docs/architecture/smp.md`), as SLUB counts `num_present_cpus`: 4 in `boot-smp-test`, 1 in most boot tests.
- **Past 8 KiB:** a block of the buddy's, page-aligned, of the smallest order holding it, as Linux's `kmalloc_large`; past `KMALLOC_MAX_SIZE` (4 MiB, the buddy's largest) `nullptr`, as the buddy refuses the order.

## Slabs

- **The first page's record** (`struct Page`, now 64 bytes, at its cap) holds the slab's: its cache, where its bytes are, its first free slot, how many slots are off its free list, and when there are at most 64 slots which are handed out and which are on its free list. Its owner says `PAGE_OWNER_SLAB`; a big block's first record `PAGE_OWNER_KMALLOC`. The buddy writes a whole record as it frees or splits a block, so a block it hands out again belongs to nobody.
- **The free list** runs through the free slots themselves: each keeps the next one's address at Linux's offset, its middle rounded down to 8 bytes, so a small overflow from the slot before does not reach it, encoded (below). A new slab links its slots in a random order of its own (below).
- **Two bits a slot:** one says it is handed out (the user's choice, Nov 26, 2026), one that it is on its slab's free list; a slot with neither is in a magazine. In the record's two words up to 64 slots, else in the slab's last words. Only the 8, 16 and 32 B classes have more, and give up 16, 4 and 1 slots to their bits (3% at most).
- **Slabs with a free slot** are on their cache's list, linked through their first records; a full slab is off it, and goes back on when a slot comes back.
- **Empty slabs kept:** a slab whose last slot comes back moves to its cache's list of empty ones, up to Linux's `min_partial`, `max(5, min(10, log2(size) / 2))`: 5 a class, 6 for 4 and 8 KiB (`keepEmpty`). Past them it goes back to the buddy, as Linux's `__slab_free`. A request takes a partly used slab first, then a kept one, then a new one, so the kept stay whole to give back. Linux counts the partly used slabs in `min_partial` too, so a busy cache keeps none and goes back and forth to the buddy at a slab's edge; ours counts only the empty. A kept slab hands its slots out in the order they came back, as Linux's; only a new one is shuffled.
- **Finding a slot's slab:** a slab of order k starts at a multiple of 2^k pages, so `kfree` reads at most four records, the page's own and those at its 2-, 4- and 8-page boundaries, and takes the first slab that reaches the page. No mark on a slab's other pages, so nothing to clear when it goes back.

## Encoded links

A slot's link is the one thing an overflow from the slot before, or a write through a freed pointer, can turn into a weapon: the slab would hand out whatever address it says. So, as Linux's `CONFIG_SLAB_FREELIST_HARDENED`:

- **Stored encoded:** the next slot's address XORed with the cache's secret and the link's own address byte-swapped (Linux's `freelist_ptr_encode`). The same next slot is stored differently in every slot; byte-swapping puts the top bits, alike in every kernel address, in the bottom byte. Each class's secret is a 64-bit number from the running core's generator at `slabInit` (`docs/architecture/random.md`).
- **Every link read is checked,** which Linux does only with debugging on: it must lead nowhere or to a slot of the same slab, at a slot's start, on the free list. Without the secret a written link decodes to noise and almost never passes; with it, it still cannot reach a slot handed out, inside one, past the slab or in a magazine. Links are read only as slots move from a slab to a magazine, so the check costs the fast path nothing.
- **A bad link** goes to the setup's `corruptLink` with the slot and where it led; the slot is handed out and the rest of the slab's list dropped, as Linux drops a corrupt freelist. The kernel panics: `slab corrupt: the free slot at ffff80000fe4afc0 links to 30f1cac04502262d, no free slot of its slab` (`boot-corrupt-link-test`: a 64 B block's whole page written over, then requests until the slab refills and reads the one link left on its list).

## Shuffled slabs

A new slab hands out its slots in a random order, so an attacker cannot line up a slot they control next to one they want to overwrite, as Linux's `CONFIG_SLAB_FREELIST_RANDOM`. Linux makes one random order a cache at boot and starts each slab at a random place in it, so every slab's order is a rotation of the same one, and learning one gives away the rest. Ours draws a fresh order for every slab.

- **Sattolo's algorithm** makes a uniformly random cycle through the slots, swapping each slot's successor with that of one before it, in place in their links; cut at a random place, the cycle is a uniformly random order, each of the n! orders being one cycle cut at one place. No scratch memory.
- **The numbers** come from the running core's generator: one `randomBelow` a slot, about 20 cycles each, only when a slab is made.
- **Tests:** every slot of a new slab handed out once, not in address order; two slabs sharing almost none of which-slot-follows-which (a rotation shares nearly all); and all 24 orders of an 8 KiB slab's 4 slots about as likely over 2400 slabs.

## Magazines

In front of the slabs, per-core magazines, Bonwick's (2001) and Linux's sheaves (6.18 on): most requests and frees touch only the running core's own stacks, never a slab or anything shared.

- **A core's:** a main and a spare magazine a class (`struct SlabMagazines`, 312 bytes a core), `nullptr` until first used; the setup's `core` callback names the running core, as the buddy's page caches. Touched by its own core only, with interrupts off, so no lock, as Linux's local lock and FreeBSD's and Haiku's. With them, the core's count of slots handed out a class (negative where it frees more than it hands out): one count for all would bounce a cache line between cores on every request; `slabSlotsUsed` sums them.
- **A magazine** (`struct SlabSheaf`) is a stack of free slots, each kept with its slab's first record, 16 bytes a slot to Linux's 8, so a request sets the slot's bit without the four-record search. Its size is Linux's `calculate_sheaf_capacity`, rounded up so a magazine fills a class: 63 slots up to 192 B (a 1024 B magazine), 31 for 256 and 512, 15 for 1 and 2 KiB, 5 for 4 and 8 KiB (96 B). Linux's are 60, 28, 12 and 4.
- **Magazines are slots** of those classes, taken from the slabs straight, past every magazine, so a magazine never asks for one itself (Linux's `SLAB_ALLOC_NO_RECURSE`). They count as used in their class.
- **A request** pops the main. An empty main swaps with a spare holding slots, else trades itself for a full one in the class's store, else fills from the slabs, all it holds (Linux's `refill_sheaf`). With no magazine to be had, the slot comes from the slab straight.
- **A free** pushes onto the main. A full main swaps with a spare with room, else becomes the spare, else goes to the store for an empty one; with the store at its 10 full ones (Linux's `MAX_FULL_SHEAVES`), the spare's slots go back to their slabs and it swaps in. With no magazine to be had, the slot goes to its slab.
- **The store** (Bonwick's depot, Linux's barn) is a class's lists of full and empty magazines, shared by every core: slots freed on one core reach another through it. No cap on empty ones, unlike Linux's 10: an empty one comes in only for a full one taken, so the two together stay within 10; cores finding room at once may each add a full one, at most a core's worth past 10, as Linux's `barn_put_full_sheaf` does not look either.
- **Locks:** a class's lists, its slabs' free lists and counts, and its store are under its lock, with interrupts off, held for one step (a slot, a magazine's fill, a magazine to or from the store), never with another class's, as a magazine is a slot of another class or its own. Linux keeps two, the node's `list_lock` and the barn's; each is taken once a magazine's worth of requests, so one is not where cores wait.
- **Bits:** a slot in a magazine has its bit clear, so a second free of it is caught on any core, as before. The handed-out bit is set and cleared atomically, outside the lock: two cores freeing slots of one slab write the same word, and of two freeing one slot at once only one finds it set. Tests: `tests/slab_cores_test.c`, on threads, with magazines and without.
- **`slabDrain`** gives every magazine's slots (each core its own, below) and every store's back to their slabs and frees the magazines, then gives every empty slab, the kept ones too, back to the buddy, and returns the pages it gave back. No timer drains them, so idle costs nothing: a request that finds no memory drains and tries once more, as the page caches. `slabCachedSlots` counts the slots in magazines.

## Giving pages back to the buddy

- **The slab is the buddy's reclaimer:** `slabInit` registers it (`struct BuddyReclaimer`, `docs/architecture/memory.md`), so a page request anywhere that finds no free block has the slab drain first, as FreeBSD's and Haiku's low-memory handlers. Linux's page allocator never reaches its slab: no shrinker covers the kmalloc caches.
- **The slab's own pages** come with `BUDDY_NO_RECLAIM`: drained halfway through filling a magazine, it would write into the magazine just freed (planting it crashed the test). When its own request fails, `slabAllocate` drains and tries once more, outside any magazine.
- **Each core empties its own magazines** (the user's choice, Dec 3, 2026; `docs/research/MEMORY.md`, "Draining across cores"): `slabDrain` empties this core's (`slabDrainThisCore`, interrupts off), then calls `drainOthers`, which the kernel wires to Linux's call-function interrupt (`smpCallOthers`, `docs/architecture/stop.md`): every other online core runs `slabDrainThisCore` in its interrupt, and the drain waits for all. Only then the stores and the empty slabs, so slabs the other cores' slots left empty go back in the same drain. No core reaches into another's magazines, so the fast path keeps no lock, as FreeBSD's `DRAIN_CPU`, which binds itself to each core in turn; illumos and Haiku lock each request instead.
- **When the call cannot be made:** with interrupts off here (an interrupt handler, a lock held with them off) the others keep their magazines and only this core's and the stores come back, as two cores calling each other with interrupts off would wait for ever. No deadlock with the drain's locks: a core takes a class's lock or the buddy's only with interrupts off, so the call never interrupts a core holding one, and the buddy calls its reclaimers without its lock.
- **Tests:** `tests/slab_test.c` drains with a stand-in call that runs each core's own drain in turn: asked once, the emptied slabs back in the same drain, a core that does not answer keeping its magazines whole, a core's own drain with interrupts off. `tests/slab_cores_test.c` runs 8 threads in 2 MiB, so they run out about 19,000 times a run, each drain asking the others through `smp/call.c` while they churn and answer between steps. Eight planted bugs caught.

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

A request is a table lookup, a pop from the core's magazine and a bit; a free up to four record reads, three checks, a bit and a push, and a compare when a slab empties. A magazine running empty or full costs a swap, a trip to the store, or a refill or flush of up to 63 slots. A new slab costs a buddy request, two passes over its slots and a random number a slot. Memory grows with what is in use, plus 40 bytes more a page of RAM in the per-page array (4096 KiB for QEMU's 249 MiB), plus the magazines: 208 bytes a core, and up to 26 magazines a core (about 13 KiB) and 10 full ones a class in the store, with the free slots they hold, plus 5 or 6 empty slabs a class (at most about 1 MiB on 16 cores, 0.7 MiB on one, most of it the 8-page slabs), all given back when pages run out. Idle costs nothing.

## At boot

After the buddy, `memoryStartPages` starts `kmalloc` on it, with magazines for every core counted, a block of every class and one of 24 KiB written, read back and freed, the magazines drained, and every slab back: `boot: slab: 13 classes, 8 B to 8192 B, slabs of up to 8 pages, magazines of 5 to 63 slots; kmalloc checked`. Once every core runs, the boot core (interrupts on for it, as Linux's boot has them) asks each other core by the call-function interrupt to take and free a slot, filling its own magazines, then drains: every core must answer and no slot stay in a magazine, else a panic. `boot: slab: 3 other cores filled their magazines and emptied them when asked, none left` (`boot-smp-test`; 0 on one core). Skipped with `test-stop-deaf`, whose CPU 1 spins with interrupts off on purpose: the call would wait for ever, as Linux's does (it only warns, after 5 s, with `CONFIG_CSD_LOCK_WAIT_DEBUG`; from memory, unchecked). Six kernel plants caught there: the vector's handler never set, the calls never readied, the slab never asking, no EOI, the wrong core's inbox answered, the drain's call emptying nothing (three panic, three outlast the runner's limit). A double `kfree` panics: `bad kfree of ffff80000fe4e000: already free` (`boot-double-kfree-test`).
