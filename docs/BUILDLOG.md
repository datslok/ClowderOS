# Build log

When each roadmap item was built, why, what was measured, and what was tried and dropped, grouped by phase. Numbers are as measured then.

When a roadmap item is ticked off, add its story here in the same branch (at most 10 bullets a branch).

**Parts:** each at most 30 KB; when this file would pass its budget, a finished phase moves to its own part, or a long phase's first steps to a part of their own.

| Part | Holds |
|---|---|
| [docs/buildlog/phase-0.md](buildlog/phase-0.md) | The planning, and phase 0: foundations |
| [docs/buildlog/phase-1-part-1.md](buildlog/phase-1-part-1.md) | Phase 1 to logging: the docs checks, the boot hand-over, the log and the panic |
| [docs/buildlog/phase-1-part-2.md](buildlog/phase-1-part-2.md) | Phase 1 from the console on: the screen console, the settings, the symbols, the banner, the review |
| This file | Phase 2: memory |

---

## Phase 2: Memory

### `research-memory` (Nov 26, 2026)

- The research first (`docs/research/MEMORY.md`): Linux, FreeBSD, Managarm, Asterinas and Haiku read in their sources for physical pages, paging and the slab; Bonwick's magazines paper for the per-core fast path.
- Four of the five use a buddy allocator; three put a per-core cache in front. All five build their own page tables; Limine's direct map is read-write-execute and its tables live in reclaimable memory.
- A surprise: on Zen 3 and 4, `rep movsb` drops to about 4 GB/s when source and destination are close within a page (glibc bug 30994); Xen moved to `rep movsq` in Jan 2026, and so do we.
- Per-page data of 64 bytes or less, as Linux and Asterinas (the user's choice, Nov 26, 2026): 1.6% of RAM, rather than Managarm's 2 bytes, since shared pages and the file cache need it later.
- The roadmap's phase 2 split into stages; KASLR and TLB shootdowns added to phase 3, PCID and user-sized slab caches to phase 4.

### `lib-memory` (Nov 26, 2026)

- `memset`, `memcpy`, `memmove`, `memcmp` in `src/lib/memory.c`, under the C standard's names so the compiler's own calls land there: `rep stosb`; `rep movsq` and a `rep movsb` tail of 0-7 bytes, as Xen on Zen 3 and 4; backward moves by words from the end; `memcmp` by words while equal.
- Renamed in the tests (`MEMORY_RENAMES`, `kernelMemcpy`, ...): the first try ran the whole test program on our functions, and a planted `memcpy` bug broke the framework ("No test matches") instead of failing a test.
- The tests' expected results go through `volatile`: a plain byte loop building the expected fill was turned by Clang into a call of our planted-buggy `memset`, so expected and actual agreed and the test passed.
- Seen to fail: `memset` one byte short, `memcpy`'s tail by `% 4`, `memmove` forward when one byte of overlap, a wrong byte in the backward copy, `memcmp` as signed and reversed, each failed a named test with its size and offsets.
- Two comments that blamed the missing `memset` rewritten (`settings.c` clears only its counts, as clearing 2 KB would be wasted).

### `memory-early` (Nov 26, 2026)

- Page tables stage 1: the early allocator in a new `src/mm/`, as Linux's memblock: the usable memory above 1 MiB and a sorted list of what was taken (at most 128 ranges, neighbours joined), handing out whole pages top down at any power-of-two alignment.
- Exact rather than a cursor per region: a cursor would lose the pages a 2 MiB alignment skips; the list keeps them, and a later page fits in the gap (`theGapAnAlignmentLeftIsUsedLater`).
- The boot logs its free memory above 1 MiB, and the boot test expects the line.
- Seen to fail: the first MiB kept, a scan stopping at the first taken range (two allocations overlapped: `everyPageCanBeTakenAndThenNoMore` got a page from a full region), no joining upward, the alignment ignored, sizes not whole pages let through, the list refusing one entry early; each failed named tests. A first plant that did not compile ran the old program and looked caught: the build's error is now read before the results.

### `paging-direct-map` (Nov 26, 2026)

- Page tables stage 2: `mm/page_table.c` builds and walks 4-level tables through a two-function `PageTableMemory` (a zeroed page; where to reach it), so the same code runs on the early allocator at boot and on a buffer of fake pages in the tests. Each piece of a mapping takes the largest page both addresses' alignment allows.
- `mm/direct_map.c` maps RAM only, as Linux, touching regions joined so huge pages span them; `mm/layout.h` holds Asterinas's layout. ACPI's tables wait for their own mapping in phase 3.
- The boot builds the kernel's top table and the direct map (not switched to yet), reads back the hand-over copy's physical address, and logs it: QEMU's 256 MiB took 36 KiB of tables with 2 MiB pages, as QEMU's default CPU has no 1 GiB pages (`cpuHas1GPages`, CPUID).
- The fake memory first crashed the test program when a planted bug followed a huge page as a table; it now stops the test with a named failure (`CHECK(isTable)`), the same bug that in the kernel would write into random memory.
- A check that a range does not cross the hole between the halves no planted bug could fail: such a range is longer than the 52-bit physical limit allows, so it was removed and the reason written beside the remaining checks.
- Seen to fail: physical alignment ignored, huge pages followed as tables, no huge bit, regions not joined, ACPI memory mapped, region edges rounded outward, the direct map executable; each failed named tests.

### `paging-kernel-image` (Nov 26, 2026)

- Page tables stage 3, split from the switch so the risky part stands alone: `mm/kernel_image.c` maps code, read-only data and data with their own rights, never writable and executable; one page left unmapped below the kernel's own 16 KiB boot stack. The linker script names each section's bounds (`arch/sections.h`).
- `mm/io_map.c` maps device memory in the vmalloc area with Linux's PAT slots 0-3, picked by write-through and cache-disable alone so 4 KiB and huge pages share the bits; the screen is mapped write-combining there, as our direct map holds only RAM. A cursor for now; the vmalloc area's allocator is on the roadmap.
- A first rule put every device mapping at a 2 MiB boundary, so a page of registers spent 2 MiB of the area; a test of a full area showed it. Now only mappings of 2 MiB or more keep their place within 2 MiB, as Linux aligns large ioremaps.
- The memory bring-up moved out of `main.c` into `init/memory.c`; each mapping is read back from the tables at boot, panicking if wrong. QEMU: 32 KiB code, 44 KiB read-only, 4256 KiB data, the screen's 4000 KiB, 68 KiB of tables.
- The new `screen mapped:` line first read `screen:`, which the hand-over's `screen: 1280x800` line already matched, so the boot test could not tell them apart.
- Seen to fail: code writable, read-only data executable, the guard mapped, the memory type dropped, no guard after a device mapping, the offset within a page lost; each failed named tests.

### `paging-switch` (Nov 26, 2026)

- Page tables stage 4: the kernel runs on its own tables. `kernelMain` moves to the kernel's own 16 KiB boot stack first, as it is mapped at the same address in both tables while the loader's stack need not be; `kernelMainOnOwnStack` then turns on no-execute, loads Linux's PAT by FreeBSD's sequence, loads CR3, then write protection, global pages, SMEP, SMAP and UMIP where the CPU has them.
- Nothing is drawn between the switch and the console's move: the screen's old address is gone with the loader's tables. A planted skip of the move made QEMU reset at the next line drawn, which the boot test reported as `QEMU closed`.
- `arch/cpu.h`: control registers, MSRs, `wbinvd`, the stack move, and one `cpuHas` over a table of CPUID bits in place of the 1 GiB check alone.
- The runner's `--cpu` and `boot-cpu-max-test` (`-cpu max`), so the 1 GiB pages and SMEP/SMAP/UMIP paths run in QEMU, not only on the real PC; QEMU's default CPU has none of them.
- The panic's call stack is now three frames deep across the stack move: `runPanicTests`, `kernelMainOnOwnStack`, `kernelMain`, the walk ending at the zeroed frame pointer.
- The switch worked on the first boot in QEMU. Faulting on purpose (writing code, read-only data, the guard page) needs exception handling, so those boot tests went onto phase 3's roadmap; pinning CR4's bits onto phase 4's.
- Seen to fail: the runner's `-cpu` dropped (its test), the console not moved (the boot test, QEMU closed).

### `panic-screen-gap` (Nov 26, 2026)

- The panic screen keeps 3 blank rows between the reason and the log (`PANIC_SCREEN_GAP_ROWS`, the user's choice, Nov 26, 2026), so a long log never crowds the picture; it used to climb to one blank row under the reason. Linux's drm_panic keeps none.
- A screen too short for the gap and one log line keeps fewer blank rows, so a line of the log always shows.
- Seen to fail: the old code failed the gap's three tests; the gap without its cap on short screens failed `aScreenTooShortForThePictureHasNone`.

### `page-array` (Nov 26, 2026)

- Buddy stage 1: the per-page array, a `struct Page` for each 4 KiB page of RAM at `PAGE_ARRAY_START`, as Linux's vmemmap. Only the array pages holding RAM's records are mapped; holes cost nothing.
- 2 MiB pages where a run's records fill one, as Linux's huge vmemmap (its 128 MiB sections make each section's records exactly 2 MiB at 64 bytes); else 4 KiB, so a small hole or a short run never takes 2 MiB.
- The record holds only its state for now (1 byte): QEMU's 249 MiB of RAM take 64 KiB of array. The buddy's fields come in stage 2, under the 64-byte cap a `static_assert` keeps.
- Built after the switch, on the kernel's own tables, so the records are written at their real address; the early allocator still hands out the pages.
- The direct map's loop joining touching RAM regions became `directMapNextRun`, shared by both.
- Worked on the first boot in QEMU.
- Seen to fail: a shared array page mapped twice, a later run clearing earlier records, clearing from the array's start, a huge page for a partial piece, no fallback when a huge page is refused, no range check, the global bit dropped, the last page not reserved, touching runs not joined; each failed named tests. The boot test failed without the array's line.

### `buddy-orders` (Nov 26, 2026)

- Buddy stage 2: orders 0-10, a free list per order linked through the blocks' first records, merging with free buddies up to 4 MiB, as Linux; the most recently freed block goes out first.
- Full pointers for the links (the user's choice, Nov 26, 2026), as Linux's `list_head`: a 24-byte record, 0.6% of RAM, over 32-bit page numbers (16 bytes, an add on every list step).
- The per-page array now holds whole 4 MiB blocks around each run of RAM, so a buddy's record is always mapped and freeing needs no range check; a hole's or a reserved page's record never says free, so nothing merges across them.
- No zones: memory below 4 GiB is a second pool, handed out last and the only one `BUDDY_LOW` gets (Managarm's choice). 4 GiB is a multiple of 4 MiB, so no block straddles it.
- The early allocator hands what it left to the buddy (`earlyMemoryNextFree`), then closes. The 1 MiB limit moved to `mm/layout.h`, shared by both.
- At boot a page is taken, written and read back through the direct map, and given back. QEMU: 197 MiB free of 249 MiB of RAM; the array is 1536 KiB. Worked on the first boot.
- Seen to fail: no merging, the buddy's order not compared, a merged buddy still saying free, the first MiB handed out, the low pool first, the low flag ignored, unknown flags, the count not lowered, a list's back link not fixed, the pool's bound off by a page, runs not widened, a taken range not skipped, a closed allocator keeping its memory; each failed named tests. Adding a range in smaller blocks changed nothing anyone sees, as merging rebuilds the same blocks. The boot test panicked with an empty buddy.

### `buddy-checks` (Nov 26, 2026)

- Buddy stage 3: every free checked, as Haiku and Asterinas; a bad one goes to the setup's `badFree`, which panics in the kernel and records in the tests, so the buddy stays pure logic.
- Found while planning: a merge left the upper half's first record saying handed out, so freeing that page again would have passed. Now every page of the buddy's that is not a block's first is `PAGE_INSIDE`.
- A bogus address far from RAM would read an unmapped record and fault, with no interrupt table yet a reboot. The array's gaps now show one zero page read-only (the user's choice over Linux's section table, Nov 26, 2026), so one bound suffices. Mapped 4 KiB at a time a 64 GiB gap took 180 tables, over the test's 128; `pageTableMapRepeated` shares one table a level, so any gap costs a few.
- A guard refusing to map into a shared table was dead code: every entry of one is present, so `pageTableMap` already refuses (`-EEXIST`); the planted bug passed, so the guard went, the bit stays as a marker for freeing tables.
- `init_on_alloc` (Linux's name) on by default, zeroing through the direct map; `BUDDY_ZERO` for one block.
- Loader-reclaimable memory joins the buddy after the switch: 46900 KiB in QEMU, 197 to 243 MiB free. If phase 3 finds Limine left something it needs there (it should not: the RSDP is firmware's), it must be copied first.
- `boot-double-free-test`: the real kernel frees a page twice and panics, `already free`.
- Seen to fail: the merged half not marked, an added block's inside not marked, no bound, one page zeroed of a bigger block, the zero flag ignored, `init_on_alloc` off by default, shared tables not reused (out of tables), writable repeats accepted, the gaps unmapped, the record count one block short, a silent bad-free handler (the boot test failed).

### `buddy-cache` (Nov 26, 2026)

- Buddy stage 4: per-core caches for orders 0-3, as Linux's `per_cpu_pages`, with its numbers (batch 63, high 252) as `pcp_batch=` and `pcp_high=`; refill and give-back as `rmqueue_bulk` and `free_pcppages_bulk`.
- A cache per pool, not one a core with `BUDDY_LOW` going around it as planned: QEMU's memory is all below 4 GiB, so the caches would never have run there; Linux keeps one per zone too.
- `PAGE_CACHED` keeps double frees caught; a cached block never merges. No idle timer: running out drains every cache and retries once.
- The kernel has one cache until phase 3; the setup's `core` callback says which runs. Boot logs 63 cached pages after the read-back check.
- Seen to fail: frees skipping the cache, no two-block minimum, the newest given back, one cache for both cores, no drain on running out, a cached block's second free not caught, order 3 not cached, low pages into the high cache, cached blocks not zeroed, the batch's default 64. Caching order 4 wrote past the lists and hung the drain: caught, as a hang.

### `slab-classes` (Nov 26, 2026)

- Slab stage 1: Linux's 13 kmalloc classes in slabs of 1-8 pages, sized by Linux's `calculate_order`; bigger sizes are buddy blocks up to 4 MiB. `kmalloc`, `kzalloc`, `kfree`, `ZERO_SIZE_PTR`, `GFP_KERNEL` and `__GFP_ZERO`, as Linux's.
- Every double free caught (the user's choice over Linux's check of the last slot only): a bit a slot, in the record up to 64 slots, else at the slab's end (8, 2 and 1 slots lost in the 8, 16 and 32 B classes). Bits at the end for every class would have cost a whole slot in the big ones, a quarter of an 8 KiB slab.
- The record grows from 24 to 56 bytes: owner, cache, the slab's start, first free slot, count and bits. The array is 3584 KiB for QEMU's 249 MiB.
- `kfree` finds a slot's slab by reading the records at the page's 1-, 2-, 4- and 8-page boundaries, so a slab's other pages carry no mark to clear.
- Two rules turned out dead and went: Linux's at-most-a-sixteenth waste never changes a kmalloc class's order (a test holds it, for 1 to 4096 cores), and a 4 MiB check the buddy's order limit already makes. The order loop it guarded would have spun forever on `SIZE_MAX`; the order now comes from the size's bit width.
- The test buffer is aligned to 32 KiB by hand: Windows' objects align to 8 KiB at most, and 8 KiB slots must land on 8 KiB.
- Slab sizes follow one core until phase 3 counts the cores (on `ROADMAP.md`).
- `boot-double-kfree-test`: the kernel frees a `kmalloc` block twice, a second block keeping the slab, and panics, `already free`.
- Seen to fail (30 plants): wrong classes for 65-96 B and the powers, no + 1 in Linux's rule, slabs past 8 pages, no room for the bits, the link at the start, 64 slots' bits at the slab's end, no bit set, no zeroing either way or for big blocks, big blocks an order short, the search stopping at 4 pages, a slab not checked to reach the page, big blocks' owner, count and inside check, a full slab not back on its list, empty slabs kept, the slab count, past the slots, inside a slot, double frees, `nullptr`, zero size, unknown flags, `kzalloc`, a name, a silent bad-kfree handler (the boot test failed).
- First missed and then fixed: a test writing slots but never freeing them, one checking the only byte the free list leaves zero, one whose memory was never dirty.

### `slab-magazines` (Nov 26, 2026)

- Slab stage 2: per-core magazines as Linux's sheaves, read from today's `mm/slub.c`: a main and a spare a core and class, a shared store a class with at most 10 full ones (`MAX_FULL_SHEAVES`). Refill fills the whole magazine, as `refill_sheaf`; a full store makes the spare flush, as `sheaf_flush_unused`.
- A magazine keeps each slot's slab with it, 16 bytes a slot: a request sets the slot's bit without searching four records, so every double free stays caught (the user's choice from stage 1), also of slots sitting in magazines. Sizes by Linux's `calculate_sheaf_capacity`, rounded up to a class: 63, 31, 15, 5 (Linux's 60, 28, 12, 4).
- Linux's cap of 10 empty magazines is left out: one comes into the store only for a full one taken, so it could never be reached (a test for it could not fail).
- Magazines are slots taken from the slabs straight, so they never ask for magazines. With none to be had, requests and frees go to the slabs.
- No timer: a request that finds no memory drains every magazine and store and tries once more. The boot check drains before counting the slabs.
- A bug of our own: `*bitWordOf(..., &bit) |= bit` read `bit` before the call set it (unsequenced in C), so no bit was ever set; split into two statements.
- Seen to fail: magazine sizes, a refill one short, one magazine for every core, no store, an 11th full magazine, no bit cleared on a free into a magazine, empty magazines left in the store by a drain, no drain on running out, no fallback to the slabs, no zeroing from a magazine.
- First missed and then fixed: the drain test never left an empty magazine in the store.

### `random` (Nov 26, 2026)

- Random numbers for the slab's hardening, and later KASLR and `getrandom`: ChaCha20 (RFC 8439) in `lib/`, a generator on it with fast key erasure as Linux's per-core one, seeded at boot from RDSEED and RDRAND (`docs/research/RANDOM.md`).
- Planned as RDRAND straight; measured against Agner's tables, RDRAND is 65 cycles a number on Zen 4 and a shuffle wants one a slot, so a generator as Linux's and FreeBSD's (the user's rule: the better result over less work).
- A refill runs 4 blocks for 224 bytes, about 20 cycles a 32-bit number without SSE; each byte handed out is zeroed, as Linux's batches.
- Each source used only after Linux's 8-sample check; the seed is both sources and the cycle counter XORed. With neither the kernel panics rather than boot on a guessable seed (`boot-no-random-test`, on QEMU's plain CPU); the runner now gives QEMU's CPU `+rdrand,+rdseed`.
- A new folder, `random/`, at layer 4 beside `mm/`: the seeding needs `arch/` and `log/`, and `getrandom` in `syscall/` will need the generator, which `init/` would hide from it.
- Seen to fail: a rotation of 15 not 16, the counter or the nonce left out, refills from block 1, the next key from the wrong bytes, handed-out bytes kept, the seed ignored, no second draw on a rejected sample, a shift of 31 not 32, Linux's check off by one.
- First missed and then fixed: two plants that left a variable unused failed to build under `-Werror`, so the old test program ran; the plant script now stops on a failed build.

### `slab-encoded-links` (Nov 26, 2026)

- Slab stage 3: a free slot's link stored as Linux's `freelist_ptr_encode`, the next address XORed with a per-class secret from the generator and the link's own address byte-swapped.
- Every link read is checked, always: nowhere, or a slot of the same slab at its start and on its free list. Linux checks only with debugging on. Free but in a magazine is not on the list, so that took a second bit a slot: the record grows from 56 to 64 bytes, its cap, and the 8 and 16 B classes give up 8 and 2 more slots to their bits. The array is 4096 KiB for QEMU's 249 MiB.
- A bad link is handed to `corruptLink` (the kernel panics); the slot goes out and the slab's remaining list is dropped, as Linux's.
- `boot-corrupt-link-test` overflows a real `kmalloc` block in the kernel: the overwritten link decoded to `30f1cac04502262d` and was refused.
- Seen to fail: no XOR, no byte swap, a zero secret, no free-list bit check, no alignment check, the range check off by one, the list not cut (the test program crashed), the bit not cleared as a slot leaves the list or set as it comes back, one bitmap's room at a slab's end.
- First missed and then fixed: the inside-a-slot target sat in a handed-out slot, which the bit check already refused; one past the slab's end in a 64-slot slab reads past the record, which passed by luck, so that case uses the 8 B class, whose next word is its own bitmap; nothing took back two freed slots, which reads a link to a freed one.

### `slab-shuffle` (Nov 26, 2026)

- Slab stage 4: every new slab hands out its slots in a fresh random order. Linux's is a rotation of one order a cache, so one slab's order gives away every other's.
- Sattolo's algorithm in place in the slots' links, then a random cut: uniform over every order, no scratch memory (an index array would have cost up to 1 KiB a class). A random number a slot from the core's generator, only as a slab is made.
- Seven tests read the list's order from the slab's record instead of assuming address order; `boot-corrupt-link-test` now writes over the block's whole page, as the slot left on the list can sit anywhere in it.
- Seen to fail: Fisher-Yates in place of Sattolo (no single cycle, slots lost), no swaps, a fixed cut, one fixed cycle a cache (Linux's rotation), a biased pick.
- First missed and then fixed: the test of two slabs compared their first 8 slots, which a rotation also changes; it now counts which slot follows which, nearly all shared by a rotation. Two tests crashed on their own helpers: a freed last slot sends the slab back to the buddy, and a full slab is off the list the helper read.


### `slab-reclaim` (Nov 26, 2026)

- Slab stage 5, after reading how Linux, FreeBSD, Haiku, illumos, Asterinas and frigg give slab memory back (`docs/research/MEMORY.md`).
- Empty slabs kept, Linux's `min_partial` a class (5, 6 for 4 and 8 KiB), on a list of their own used after the partly used. Linux counts partly used slabs in it too, so a busy cache keeps none; ours counts only the empty.
- The buddy got reclaimers, as Linux's shrinkers: out of blocks, it asks each, then drains its caches, then tries once more. The slab is one, so any page request gets the magazines' and kept slabs' pages back, as FreeBSD and Haiku do; Linux never reaches its slab. No timer, unlike FreeBSD's 20 s and illumos' 15 s.
- `BUDDY_NO_RECLAIM` for the slab's own slabs: reclaiming there drained the magazine being filled, and the slab wrote into it (planted, the test program crashed).
- `slabDrain` gives back the kept slabs too and returns the pages; three old tests now drain where they expected a slab gone at once, and the shuffle test drains each round for a fresh slab.
- Seen to fail: no reclaimer asked, only the first, the flag ignored, the caches drained before the reclaimers, reclaimers asked on every request (crashed), one slab too many kept, none kept, an empty slab before a partly used one, the kept ones not drained, `min_partial` not by the size's log.
- First missed and then fixed: a planted bug and its undo in the same second left make's build stale, so two bugs looked uncaught; the script now waits before each build. 4 KiB keeps 6, not 5, by the formula: my first note was wrong.

### `rbtree` (Nov 26, 2026)

- Slab stage 6 of 8 after the vmalloc research (`docs/research/VMALLOC.md`): Linux's tree of free ranges, lowest fit with alignment, over vmem's power-of-two lists, as alignment is the area's daily work; freed pages only after the TLB flush, as Managarm, not before it, as Linux. The old stage 6 split into 6-8 on the roadmap.
- A red-black tree in `src/lib/`, shaped as Linux's: intrusive, the colour in the parent word's low bit, the caller walking down by its own key and naming the link; the textbook's insert and erase, `nullptr` for missing children.
- Augmented by one callback, run on both nodes of each rotation, lower first, and on every node up to the root: no early stop until measured.
- Tested by checking every rule after every change (order both ways, parent links, red under red, black heights, depth at most 2 log2(n + 1), two augmented values against a recount), with keys in order, the root erased 255 times, equal keys and 20000 random changes.
- Seen to fail, all 16: the red uncle left red, no inner rotation (the tests hung), the root left red (the next insert crashed, finding no grandparent), a moved subtree's parent link, no update or the wrong order after a rotation, no update after an erase, only one node of the path updated, the successor's colour, the removed colour read from the wrong node (crashed), each of the erase's four cases skipped or miscoloured, `rbNext` and `rbPrevious` wrong.
- First missed and then fixed: the planting script waited 600 s for each hung run; it now stops one after 60 s and counts it caught.

### `vmalloc-addresses` (Nov 26, 2026)

- Slab stage 7 of 8: the vmalloc area's addresses, as Linux's vmap areas (`docs/research/VMALLOC.md`). Free ranges in the augmented red-black tree by address, the largest free range below each node; handed-out ranges in a second tree, so a free of anything not handed out is refused. A guard page after every range.
- Lowest fit in one walk down, as Linux's `find_vmap_lowest_match`, with an alignment and a phase (address = phase modulo align), so `ioMap` keeps a large mapping's place within 2 MiB. The search pads by `align - a page`, not Linux's `align - 1`, since every start is a page multiple.
- Every record had before anything changes: running out of records leaves the area as it was. A range wholly used moves its record to the busy tree, so a request costs at most two records.
- The boot's screen is mapped before the slab exists, so `io_map.c` keeps its cursor for those, records each (at most 8), and `ioMapUseArea` hands them to the area, as Linux's `vm_area_register_early`. The cursor now also takes the lowest place at the phase, not the next 2 MiB boundary.
- A mapping that fails part way keeps its range, as the pages mapped before the error stay mapped; undoing it is on stage 8. `EBUSY` (16) added for a take over a busy range.
- Tested against a page-by-page model over 20000 random requests and releases, every rule checked after each (order, no gaps or overlaps, free ranges never touching, the largest-below values, counts and records).
- Seen to fail: no left walk (not lowest), no merge with the range after, a record leaked on a failed split, no guard page, the largest-below value not updated up the path, a free inside a range accepted, a take over a busy range; in `io_map`: nothing taken over, the area never used, a cursor mapping not recorded, a failed mapping's range given back, no limit on recorded mappings.
- First missed and then fixed: the take over a busy range slipped through, as the test's takes found no free range before them; a take starting free and running into a busy range now catches it. The boot's line rounded 4004 KiB down to 3 MiB, so it logs KiB.

### `vmalloc-unmap` (Nov 26, 2026)

- Slab stage 8 of 10, after reading Linux's `mm/vmalloc.c` and `arch/x86/mm/tlb.c` (saved in `docs/research/VMALLOC.md`). The old stage 8 split into 8-10 on the roadmap.
- `pageTableUnmap` clears a range's pages, holes skipped; the tables stay, as Linux's `vunmap_pmd_range` never frees one. A range cutting a huge page or reaching a shared table is refused, checked whole before anything is cleared.
- `tlbFlushKernelRange`: one `invlpg` a page up to Linux's ceiling of 33 pages, the whole TLB above, through `TlbOps` so the tests count the calls. `cpuInvalidatePage` in `arch/cpu.h`.
- Page tables come from the buddy once it is up (`KernelMemory.tables`), as the early allocator is closed by then.
- A boot check remaps a page the TLB holds and flushes, by page and whole; QEMU keeps stale entries as a real CPU does, so with either flush left out the kernel panics (both planted).
- Seen to fail: nothing cleared, cleared before checking, shared tables not refused, a page cut at its end accepted, the present bit left, the ceiling off by one, no rounding up, the same page flushed each time.
- First missed and then fixed: a page cut at its start passed, as each such test also ran past the page's end; a range from inside a huge page to its end now catches it.
