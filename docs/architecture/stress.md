# Stress tests

Covers: `src/mm/memory_stress.c`, `src/mm/memory_stress.h`, `src/lib/pattern.c`, `src/lib/pattern.h`

How the allocators are stressed: on Windows against models (`tests/buddy_test.c`, `tests/slab_test.c`, `tests/vmalloc_test.c`), and in the kernel on real pages, run by the boot test's `test-stress` switch, never in a normal boot. Why and what others do: `docs/research/STRESS.md`.

## The pattern

`lib/pattern.h`, shared by both: each byte of a block written from its address XOR a key drawn afresh for the block (`patternFill`), checked by `patternCheck`, which gives the offset of the first wrong byte; `patternCheckZero` checks a block zeroed. A block written over by another, or reached at the wrong address, shows which byte. Whole words where the address and size allow.

## On real pages

`memoryStressPages`, over the kernel's buddy, through its `reach` (the direct map):

- **Rounds:** every free page taken in blocks of one order until the buddy says none is left, orders 10 down to 0, then 10 again (`MEMORY_STRESS_ROUNDS`, 12). Each block is patterned, checked and given back before the next round.
- **No memory of its own:** the held blocks are chained through their first two words, the next block's address and the key, so taking all memory needs nothing else.
- **What is patterned:** one block in 64 (its key's low bits zero) whole, the rest each page's first and last words. Every byte took 25 s in QEMU; the allocators' bugs are whole pages (one handed out twice, a wrong address, a merge missed), which a page's edges show.
- **The checks:** each block zeroed when the buddy zeroes everything; each round ending with no block of its order or above on the lists; no fewer pages free after than before (the slab's reclaimer may give some back); the last order-10 round taking as many blocks as the first, so every page merged back.

In QEMU's 256 MiB: 55 blocks of order 10 up to 61,636 of order 0, `61633 pages free before, 61636 after`.

`memoryStressHeap` then takes 20,000 random steps of `kmalloc` (mostly up to 8 KiB, one in 32 up to 64 KiB, past the slab) and `vmalloc` (one in 8; mostly up to 64 pages, one in 16 up to 5 MiB, so 2 MiB pages are used), at most 512 blocks live in a static table, each patterned whole and checked when freed, all freed at the end.

A problem panics: `test-stress: changed while held: the block at <address>, order <n>, byte <offset>`, or `test-stress: a kmalloc block changed while held: <address>, <size> bytes, byte <offset>`. The boot test: `docs/architecture/boot-tests.md`.

**Cost:** each round touches every free page once; the heap round's 20,000 steps. 5.5 s in QEMU with `init_on_alloc=0`, against 2.5 s for a plain boot; nothing in a normal boot.
