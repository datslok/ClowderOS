# Build log: phase 2, part 2

Part of [the build log](../BUILDLOG.md): phase 2 from the slab to its close. Numbers are as measured then.

---

## Phase 2: Memory, from the slab on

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

### `vmalloc-pages` (Nov 26, 2026)

- Slab stage 9 of 10: `vmalloc`, `vzalloc`, `vfree` in `mm/vmalloc.c`. Each whole 2 MiB piece one 2 MiB block in a huge page, the tail in 4 KiB pages; without a 2 MiB block the whole buffer again in 4 KiB pages, Linux's fallback. Linux maps huge only on request (`VM_ALLOW_HUGE_VMAP`) and rounds the tail up to 2 MiB; ours does neither.
- A page list a buffer, a block an entry with its order in the low bits, from `kmalloc`; the area's ranges got `use` and `owner`, and `vmallocAreaFind`, so a vfree finds its list and refuses a range of another use.
- `vfree` unmaps, flushes, then gives back pages, list and range, as Managarm; a mapping failing part way is unmapped and flushed before its blocks go back, so stage 10 keeps only the failed `ioMap`.
- The boot's check first panicked twice: the kmalloc'd list kept a slab page, then a table page made for the tail stayed after the unmap, as tables do. The check counts both; measured by printing the numbers on the second failure, not guessed a third time.
- Seen to fail: pages freed before the flush, no flush, never huge, no fallback, huge buffers not 2 MiB-aligned, a range of another use freed (the test program crashed on its missing list), the range kept after a failed mapping, never zeroed, blocks kept when the buddy runs out, a part-way mapping left mapped or not flushed, `nullptr` not ignored; at boot, vfree keeping the pages (panicked).
- First missed and then fixed: the alignment plant would have passed, as the first buffer sat at the area's start, already aligned; a small buffer now comes first. A part-way failure had no test; tables run out after the huge page now.

### `iounmap` (Nov 26, 2026)

- Slab stage 10 of 10: `ioUnmap`, Linux's `iounmap`, in `mm/io_map.c`. The mapping at an address in its first page is unmapped, flushed, and only then its range given back, as `vfree`; device memory was never the buddy's, so no page goes back.
- A new use, `VMALLOC_USE_IO`, on every range `ioMap` makes and every one the area takes over from the cursor, so `ioUnmap` refuses a vmalloc buffer and `vfree` a device's mapping. Anything else goes to `badUnmap`, which panics; Linux only warns.
- `IoMap` now holds its setup (tables, root, TLB, `badUnmap`), so `ioMap` lost three arguments; `ioMapUseArea` names the buddy's tables for later mappings. The early tables' `PageTableMemory` became static in `init/memory.c`, as the map keeps a pointer to it.
- A failed `ioMap` is undone: unmapped, flushed, the range given back. On the cursor the record is dropped and the cursor goes back past the mapping before, not to the failed one's aligned start (the first try did that; its test caught it).
- `ioUnmap` on the cursor drops the record, so the area never takes it; the last one moves the cursor back.
- The boot maps the screen's first page a second time and takes it back, checking it unmapped and its range free. `boot-bad-vfree-test` frees a vmalloc buffer twice and expects the panic.
- Seen to fail: no undo on failure, the range kept, the range released before the flush, a range of any use unmapped, the taken-over ranges without their use, the tables not handed over, a record not dropped, the cursor not moved back, `nullptr` not ignored, and `vfree` taking a device's range.

### `memory-stats` (Nov 26, 2026)

- Research first, for the whole stress-test step: how Linux, FreeBSD, Haiku, Managarm, Asterinas and mimalloc stress their allocators, and Linux's memory formats, saved in `docs/research/STRESS.md`; the step split into three stages on the roadmap (the user's go).
- Stage 1 of 3: the buddy counts the blocks on each list and pool (Linux's `nr_free`) and the pages it was given (managed pages), one add a list change; the slab already counted its slabs and slots.
- `mm/memory_stats.c` prints Linux's own text from them: `mem_init_print_info`'s `Memory:` line and `/proc/buddyinfo`'s line a pool, the low pool named DMA32 and the high Normal. Phase 4's `/proc` files will print the same.
- The free count is the lists only, as Linux's `nr_free_pages` leaves out the per-cpu pages; so the line says 246324K where `boot: buddy:` says 240 MiB with the 63 cached pages.
- `kernelBssStart` and `kernelBssEnd` added to the linker script for the line's rwdata and bss.
- Seen to fail: no count on a list push or unlink, managed pages not counted or in the wrong pool, the pool names swapped, reserved taken from free, an order left out, a cut text's length wrong.
- First missed and then fixed: the test's expected columns were one space too wide (`%6lu` is five spaces and a digit); adjacent string literals in the format were re-split by clang-format, so the line is appended in three pieces.

### `caracal-apps` (Dec 1, 2026)

- The user's choice: ClowderOS's own apps in Caracal, the user's own language, and the default for new ones; the kernel stays C, the compositor too until Caracal can call C.
- `docs/research/APPS.md` holds why it fits (Caracal's library makes system calls directly, so it runs from phase 4) and what it needs: Wayland spoken directly, and calling C for NVIDIA's Vulkan driver.
- Roadmap: a Caracal hello world in phase 4's milestone, the Wayland and calling-C step in phase 10, the file manager, settings app and installer in Caracal in phase 15.

### `vmalloc-huge-over-table` (Dec 1, 2026)

- Stress stage 3 of 4, found by stage 2's vmalloc stress test before it was committed: a small buffer freed leaves its table (tables stay, as Linux's), and a later 2 MiB piece landing on that slot got `-EEXIST`, so `vmalloc` returned `nullptr` with half the RAM free.
- As Linux's `vmap_try_huge_pmd` and x86's `pmd_free_pte_page` (read in Linux's master): the table unhooked, one `invlpg` for the paging-structure caches, then freed. `pageTableUnhookEmptyTable` checks the table empty first, which Linux assumes; 512 reads, only on this path.
- `PageTableMemory` got `free`. Tables come from two places: the buddy's go back with `buddyFree`; an early allocator's (reserved, never the buddy's: the screen's mapping) is handed over with `buddyAdd`, as Linux's `free_reserved_page`. `buddyFreeTablePage` picks, and says which, so the boot's count of tables held (`tablePagesHeld`, was `tablePagesTaken`) stays true.
- The tests' table pages (`page_table_helpers.c`) are handed out again once freed, or a long run ran out of its 128: the first stress run after the fix failed with 127 used. Reaching a freed page fails the test.
- Seen to fail: no room made, the table freed before the flush, no flush, the table never freed, emptiness not checked or stopping one entry short, a huge page unhooked as a table, an unaligned unhook, an early table freed as the buddy's (a bad free), every table handed over as new RAM (a double free missed).

### `stress-host` (Dec 1, 2026)

- Stress stage 2 of 4: a test each for the buddy, the slab and vmalloc, 100,000 random steps against a model, fixed seeds, in their own test files so they reuse each one's setup; patterns and the zero check shared in `tests/stress_helpers.c`.
- Buddy: two cores with Linux's cache sizes, order k with chance 2^-(k+1). Checked every step: blocks in RAM, aligned, no page out twice, zeroed when asked, patterns intact; a request fails only when no block of its order fits among the free pages (caches drain when out); free plus handed out is all, and the lists' block counts (stage 1's) plus the caches are the free pages.
- Slab: four cores with magazines, freed on a random core, 1 B to 64 KiB, each power of two as likely. The model holds every 8-byte piece; alignment as promised, checked against the smallest class that fits, read plainly from the caches. All drained at the end, every page the buddy's again.
- vmalloc: 1 B to 4 MiB, at most half the RAM held, so a request must never fail. The model holds the area's pages (guard pages too) and the RAM's; pages patterned in their first and last 8 bytes only, as vmalloc never writes inside a page. It found the bug fixed in `vmalloc-huge-over-table`.
- The plan's pattern was wrong: one key for every block lets two overlapping blocks write the same bytes, so a fresh key a block. My own first vmalloc run failed on a bug of the test's: `pageTableTranslate` already adds the offset, and adding it again wrote 4 KiB too far.
- Measured with `--times`: buddy 0.08 s, slab 0.17 s, vmalloc 0.5 s. The buddy's zero check through `REQUIRE_EQUAL` a byte took it to 1.0 s; a word at a time, 0.19.
- Seen to fail, the buddy: no cache drain when out, no merging, a split handing out the wrong half, `BUDDY_ZERO` ignored, free pages miscounted, a cache drain stopping early, the next block's bytes zeroed, a cached block handed out twice.
- The slab: a power class one too small, 89-96 B in the 64 B class, `__GFP_ZERO` ignored, a big block one order short; a slab given back with a slot out crashed the test program. vmalloc: no room made for a huge page, a page kept on vfree, no guard page, `vzalloc` not zeroed, mapped executable.

### `new-session-skill` (Dec 1, 2026)

- The end-of-session routine was a private memory note since the first day, written before CLAUDE.md's "a rule, not a memory"; now a skill, `new-session`, from Ocelot's (the user's go). The memory note is gone; the progress note stays private, as it holds what the repo can't.

### `memories-to-rules` (Dec 1, 2026)

- CLAUDE.md's "a rule, not a memory" applied to Claude's older memory notes (the user's go): how the user wants work done is now `.claude/rules/working.md`, the Windows tooling lessons `.claude/rules/tooling.md`, and which hardware may be named is in `docs/architecture/personal-check.md`. The roadmap's ticks were already in the `docs-review` skill.
- Only private facts stay in memory: who the user is, the progress note, and that the private word list is not filled yet.
- New in the tooling rule, from this session: `make test` fails from Git Bash (MSYS2 loses the home folder), and files edited by a script are clang-formatted, as the format hook only sees Edit and Write.

### `test-stress` (Dec 1, 2026)

- Stress stage 4 of 4: the kernel's own stress test on real pages, `mm/memory_stress.h`, behind the `test-stress` switch; `boot-stress-test` runs it. Every free page taken in each order, 10 to 0 and 10 again, patterned, checked, given back; then 20,000 random `kmalloc` and `vmalloc` steps.
- The pattern moved from `tests/stress_helpers.c` to `lib/pattern.h`, so the kernel and the Windows tests share it (renamed `patternFill`, `patternCheck`, `patternCheckZero`).
- The held blocks are chained through their own first words, as taking all memory leaves none for a list.
- Measured in QEMU (256 MiB, a plain boot 2.5 s): every byte of every block, 26 s. Only each page's first and last words, and one block in 64 whole: 9.4 s, of which 4.3 s was the buddy zeroing every block (`init_on_alloc`); without it, 5.5 s. The boot test runs with `init_on_alloc=0`, and the Windows test checks the zeroing.
- The checks: zeroed when the buddy zeroes; no block of the round's order left on the lists after `-ENOMEM`; no fewer pages free after; the last order-10 round as big as the first, so everything merged. QEMU: 55 order-10 blocks, 61,636 pages at order 0, 3 more pages free after (the slab's drain).
- Seen to fail, on Windows: a split leaving the handed-out block on its list, merges stopping below order 10, freed pages lost, zeroing skipped. In QEMU: the order-10 round given order-9 blocks (QEMU died), a `kmalloc` class too small (the slab's link check panicked first), an odd-sized block handed out twice (`test-stress: a kmalloc block changed while held`). A 64 B duplicate hit vmalloc's own records first.

### `laptop-first` (Dec 1, 2026)

- The user found an old laptop (Intel Kaby Lake, 2017) for testing, and chose it as the first real machine: its disk holds nothing that matters, so the kernel's first steps on real hardware risk nothing; it is Intel where the dev PC is AMD, so code working on only one shows; and testing does not take the gaming PC. The dev PC follows.
- It has no serial port: on it, the log is the screen. Its model is in `CLAUDE.local.md`, as the user's own device.

### `memory-stats-screen` (Dec 1, 2026)

- Stress stage 5, phase 2's milestone, "memory stats on screen": the `Memory:` and buddyinfo lines already went to the screen with every log line, but only the serial log was checked. `boot-screen-test` now reads them back from QEMU's picture: the boot line's start in grey, its end (so the 150-odd characters fit 160 columns), and the DMA32 pool's line.
- A separate, friendlier table on screen was left out: Linux's lines are what phase 4's `/proc` files print, so they stay the one text.
- Seen to fail: the screen console dropping any text holding `Memory:` or `Node 0,` (serial untouched); the three new checks failed, the others passed.
- The user checked it in a QEMU window (Dec 1, 2026): the buddyinfo line's blocks add up to the `Memory:` line's free 246300K. Phase 2's milestone ticked.

### `close-phase-2` (Dec 1, 2026)

- Phase 2 closed with the `docs-review` skill: the heading `(done, Nov 26-Dec 1 2026)`, phase 3 current, the status line and README's status; the OS guide's chapter 2, memory, from virtual addresses to the stats on screen.
- The build log's phase 2 entries from the slab on moved to this part, as `BUILDLOG.md` neared its 30 KB.
- memory.md's example boot lines brought up to today's boot (the kernel's code grew from 59K to 63K since they were taken); `mm/`'s line in `docs/LAYOUT.md` names vmalloc, device mappings, the TLB flush, the stats and the stress test.
- README gained the runner's `--visible` command; the working rule now says a look at the screen is a command opening a window, as the user had no program to open the screen test's `.ppm` picture.
- The guide's stats section says the `Memory:` line's free count is the buddyinfo blocks added up, by construction: Claude had first called their agreement a cross-check.
- The docs check's 41 warnings left as they are: Linux's own names quoted on purpose (`pr_emerg`, `subtree_max_size`), the dates of the user's choices, and budgets, not measurements.
