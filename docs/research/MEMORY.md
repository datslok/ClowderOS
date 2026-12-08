# Memory: physical pages, paging, the slab

How the kernel should hand out physical memory, build its page tables and allocate small objects, from Linux, FreeBSD, Managarm, Asterinas and Haiku. Written Nov 26, 2026, before the code; the plan for phase 2.

Tags: **[read]** is stated in a source, **[inf]** is our inference, **[unverified]** was recalled or summarised, not read in the source itself.

## Sources

- Linux (github.com/torvalds/linux, master): `mm/page_alloc.c`, `mm/mm_init.c`, `include/linux/mmzone.h`, `mm/Kconfig`, `security/Kconfig.hardening`, `arch/x86/realmode/init.c`, `Documentation/mm/physical_memory.rst`; `Documentation/arch/x86/x86_64/mm.rst`, `arch/x86/kernel/head64.c`, `arch/x86/mm/{init.c,init_64.c,tlb.c,kaslr.c,pti.c}`, `arch/x86/mm/pat/memtype.c`, `arch/x86/kernel/cpu/common.c`; `include/linux/slab.h`, `mm/slub.c`, `mm/slab_common.c`, `mm/vmscan.c`, `mm/shrinker.c`, `mm/kasan/quarantine.c`, `arch/x86/lib/{memcpy_64.S,memset_64.S}`.
- FreeBSD (github.com/freebsd/freebsd-src, main): `sys/vm/{vm_phys.c,vm_page.c,vm_pageout.c,uma_int.h,uma_core.c}`, `sys/kern/kern_malloc.c`, `sys/amd64/include/{vmparam.h,pmap.h}`, `sys/amd64/amd64/pmap.c`.
- Managarm (github.com/managarm): `kernel/thor/generic/physical.cpp`, `kernel/common/physical-buddy.hpp`, `kernel/eir/generic/memory-layout.cpp`, `kernel/thor/arch/x86/paging.cpp`; frigg's `include/frg/slab.hpp`.
- Asterinas (github.com/asterinas/asterinas, main): `ostd/src/mm/frame/{allocator.rs,meta.rs}`, `osdk/deps/frame-allocator/src/`, `ostd/src/mm/kspace/mod.rs`, `ostd/src/mm/page_table/`, `ostd/src/mm/tlb.rs`, `ostd/src/arch/x86/mm/pat.rs`, `ostd/src/mm/heap/mod.rs`, `osdk/deps/heap-allocator/src/{slab_cache.rs,allocator.rs}`.
- illumos (github.com/illumos/illumos-gate): `usr/src/uts/common/os/{kmem.c,vmem.c}`, `usr/src/uts/common/os/vm_pageout.c`.
- Haiku (github.com/haiku/haiku, master): `src/system/kernel/vm/vm_page.cpp`, `headers/private/kernel/arch/x86/arch_kernel.h`, `src/system/kernel/arch/x86/paging/64bit/`, `src/system/kernel/slab/{allocator.cpp,slab.cpp,ObjectCache.h,ObjectCache.cpp,ObjectDepot.cpp,MemoryManager.cpp}`, `src/system/kernel/low_resource_manager.cpp`.
- Limine's protocol, vendored: `external/limine-protocol/PROTOCOL.md` (HHDM, Memory Map, Machine State at Entry).
- Papers and threads: Bonwick, "Magazines and Vmem", USENIX 2001; Huang Ying, "mm: PCP high auto-tuning" (Sep 2023, lkml); the SLUB sheaves series (lkml.iu.edu/2508.3/04511.html, LWN 1010667); glibc bug 30994; Xen's Jan 2026 `rep movsb` commit (patchew.org); GCC's "Standards" page; Clang's command guide.

## Physical memory

| Kernel | Structure | Per-page data | Per-core cache | Bad free |
|---|---|---|---|---|
| Linux | Buddy, orders 0-10 (4 MiB), free lists per order and per migrate type | `struct page`, 64 bytes [unverified], allocated from memblock at boot, a virtual array (vmemmap) with holes unmapped | `per_cpu_pages`: orders 0-3, `batch` 63 for zones of 256 MiB and up, `high` from the low watermark, at least 4 × batch | Checks only with `CONFIG_DEBUG_VM` or `check_pages=1` |
| FreeBSD | Buddy, orders 0-12 (16 MiB), free lists per domain, list and pool | `vm_page`, about 104 bytes [unverified], carved from the end of the usable list | A UMA cache zone per domain, at most 0.1% of its pages | Panics on a page with references; order checked under `INVARIANTS` |
| Managarm | Buddy as a tree: one `int8_t` per node, the largest free order below it | About 2 bytes per page, no per-page struct | None | Debug assert |
| Asterinas | Buddy, orders up to 32 globally | 64-byte slots, a virtual array indexed by address | A local buddy below order 18, and 12 single pages plus 6 runs each of 2, 3, 4 pages | A reference count swapped atomically: a double free is refused |
| Haiku | No buddy: one array of pages, a free queue and a pre-zeroed queue | `vm_page` per page | None | Panics, always on |

All read in their sources, except the sizes marked.

- **Merging:** a block's buddy is its page number XOR 2^order (Linux, FreeBSD). Merging stops at holes: FreeBSD checks segment bounds, Linux never merges across a 128 MiB section [read; the size unverified].
- **Low memory:** Linux reserves the whole first 1 MiB unconditionally (`reserve_real_mode`). Zones on x86-64: DMA below 16 MiB, DMA32 below 4 GiB, then normal [read]. Managarm has no zones; it prefers memory above 4 GiB, so low memory stays for 32-bit devices [read].
- **Locks:** one lock per zone in Linux (`zone->lock`, interrupts off); the per-core cache has its own and falls back to the zone on contention [read]. On 224 cores building the kernel, the zone lock took 43.6% of cycles; auto-tuning the per-core cache's size cut it to 9.8% [read, Huang Ying].
- **Fragmentation:** Linux keeps 2 MiB blocks of one kind (movable, unmovable, reclaimable), so unmovable kernel data does not scatter through memory that could become huge pages [read].
- **Zeroing:** Linux and Asterinas zero when asked, at allocation; FreeBSD remembers which free pages are already zero; Haiku zeroes 32 pages at a time in a background thread [read]. Linux's `init_on_alloc` zeroes every allocation for "<1%, some synthetic up to 7%"; `init_on_free` costs 3-5%; both off by default [read].
- **Holes and huge maps:** a virtual array of per-page data with only the present parts mapped (Linux's vmemmap, Asterinas) keeps lookup constant-time over holes [read].
- **Loader memory:** Asterinas never reclaims Limine's reclaimable memory [read]. Linux frees EFI's boot-services memory late [unverified].

## Paging

**Layouts (4-level, 48-bit addresses):**

| Kernel | Direct map | Other areas | Kernel image |
|---|---|---|---|
| Linux | 64 TB at `ffff888000000000` | vmalloc 32 TB, page array 1 TB, per-core entry areas 0.5 TB; gaps of 0.5-2 TB between | `ffffffff80000000`, 512 MB (1 GiB with KASLR); modules above |
| FreeBSD | 4 TB at `fffff80000000000` | Kernel map 2 TB at `fffffe0000000000`; a recursive page table slot | `ffffffff80000000` |
| Managarm | A quarter of the address space (64 TiB) | 2 GiB kernel area, framebuffer, stacks | Its own loader builds it |
| Asterinas | 64 TiB at `ffff800000000000` | vmalloc 32 TiB at `ffffc00000000000`, page data 1 TiB at `ffffe00000000000` | `ffffffff80000000`, 1 GiB; the top page left unused (an erratum) |
| Haiku | 512 GiB at `ffffff0000000000` | Kernel space 1 TiB | `ffffffff80000000` |

All read. Linux, FreeBSD and Haiku also support 5-level paging (57-bit addresses), Linux choosing it at boot when the CPU has it [read].

- **Own tables:** all five build their own instead of keeping the loader's [read]. Limine's direct map is read-write-execute; its page tables' layout is undefined and they live in reclaimable memory; its memory-type table (PAT) differs from Linux's [read, PROTOCOL.md]. Since revision 3 it maps only usable, reclaimable, kernel and framebuffer memory [read].
- **Huge pages:** Linux maps the direct map with 1 GiB pages where aligned, 2 MiB at the edges, 4 KiB at unaligned ends; FreeBSD the same, and splits a huge page when part of it changes type [read].
- **RAM only:** Linux's direct map covers only RAM, since a hole "cannot be marked as UC by MTRRs"; device memory is mapped elsewhere (ioremap) as uncached or write-combining [read]. FreeBSD maps holes too and fixes types later [read].
- **Write xor execute:** Linux makes read-only data read-only and everything after the code non-executable (`mark_rodata_ro`) [read]. Asterinas still maps its code read-write-execute, "TODO" [read]: the shortcut to avoid.
- **CPU protections:** Linux turns on SMEP (the kernel cannot run user code), SMAP (the kernel cannot read user memory unless it says so) and UMIP, and pins them so they cannot be turned off later [read].
- **Memory types (PAT):** Linux's table is 0 WB, 1 WC, 2 UC-, 3 UC, 4 WB, 5 WP, 6 UC-, 7 WT, WT in slot 7 so an erratum dropping the high bit lands on a safe type [read]. A RAM page may change type only from WB, and its direct-map alias changes with it, so no page has two types at once [read].
- **The shared top half:** Managarm and Asterinas create every top-level kernel entry (256-511) at boot, so each process's table copies them and they never change [read]; Linux pre-allocates the vmalloc ones because syncing later "can be expensive" [read].
- **TLB flushes across cores:** Linux flushes a range page by page up to 33 pages, then everything; it uses AMD's broadcast `invlpgb` when present [read]. Asterinas reuses a freed page only after every core has flushed [read].
- **PCID:** Linux keeps 6 recent address spaces per core, Managarm 8, so a switch need not flush the TLB [read].
- **Meltdown:** AMD is on Linux's list of CPUs not affected, so page-table isolation stays off on Zen 4 and kernel pages can stay global [read, `common.c`, `pti.c`].
- **KASLR:** Linux places the kernel in about 500 slots (about 9 bits) and moves the direct map, vmalloc and page array at 1 GiB steps (about 15 bits each) [read; the slot count partly unverified]. Managarm, Haiku and Asterinas use fixed addresses [read].

## The slab and the kernel heap

- **Bonwick's slab:** a slab is one or more pages cut into equal objects; empty slabs go back when memory is low [read]. His 2001 magazines put a stack of objects in front of each core, a loaded and a previous one, with a shared depot behind: an allocation and free cost 356 ns against 743 ns before, scaling linearly to 16 cores [read].
- **Linux's sizes:** `kmalloc` classes are powers of two from 8 B to 8 KiB plus 96 and 192; above 8 KiB it goes straight to the page allocator [read]. A power-of-two size is aligned to itself [read]. FreeBSD's go from 16 B to 64 KiB; Haiku's 38 classes from 16 B to 16 KiB [read].
- **Linux's fast path, now:** since 6.18, per-core "sheaves", which are Bonwick's magazines (a main and a spare per core; 60 objects below 256 B, 26 below 1 KiB, 12 below a page); 7.0 removed the older per-core slab [read]. They were 11-31% faster on a Ryzen 7 5700 [read]. FreeBSD and Haiku run their per-core buckets with preemption or interrupts off, no atomics [read].
- **Where the free list lives:** Linux keeps the next-free pointer inside the free object, near its middle [read]; FreeBSD a bitmap in the slab's header [read]; frigg finds the header by masking the address to its 256 KiB-aligned slab [read].
- **Hardening (Linux):** the next-free pointer stored XORed with a secret and its own address; a shuffled order in each new slab; separate caches for sizes user space picks; 16 copies of each kmalloc class chosen by the caller's address, for about 7 MB [read]. All cheap; off by default, on in distributions [read; the distributions unverified].
- **Giving back:** Linux keeps 5-10 partly used slabs per cache and frees empty ones past that [read]; FreeBSD trims each cache to its working set every 20 seconds [read]. In detail below.

## Giving slab memory back

Read Nov 26, 2026, for the slab's stage 5: which empty slabs a cache keeps, and who asks for them back when pages run out.

- **Linux keeps:** `min_partial = max(5, min(10, ilog2(size) / 2))` (`MIN_PARTIAL`, `MAX_PARTIAL` in `mm/slub.c`): 5 for every kmalloc class but 4 and 8 KiB's 6 [inf, from the formula]. It counts partly used and empty slabs together (`nr_partial`, one list); `__slab_free` discards a slab that empties when `nr_partial >= min_partial`, else keeps it at the list's tail [read]. So a cache with 5 partly used slabs keeps no empty one [inf].
- **Linux under pressure:** a failed allocation runs direct reclaim, then `drain_all_pages` of the per-core page lists, once (`drained`), and retries [read]. Nothing reaches SLUB: no shrinker covers the kmalloc caches; sheaves (2 a core, 10 full and 10 empty a node's barn) and kept slabs go back only on `kmem_cache_shrink`, destroy or memory unplug [read].
- **Linux's flush across cores:** `flush_all_cpus_locked` queues a work item on each core with sheaves in use (`queue_work_on`, the `slub_flushwq`), not an IPI; `drain_all_pages` frees other cores' page lists under their locks [read]. `smp_call_function_many` warns when called with interrupts off: "Can deadlock" (`kernel/smp.c`) [read].
- **Draining across cores, elsewhere:** illumos (Bonwick's magazines) gives each core's magazines a lock, `cc_lock`, which `kmem_cache_magazine_purge` takes in turn; Haiku's depot takes a read-write lock for reading on every request, for writing in `object_depot_make_empty` [read]. Ours (the user's choice, Dec 3, 2026): each core asked to empty its own by Linux's call-function interrupt, so the fast path keeps no lock (`smp/call.h`).
- **FreeBSD:** empty slabs wait on `ud_free_slab` until `keg_drain`, which keeps only `uk_reserve` items' worth, 0 by default [read]. Every 20 s (`UMA_TIMEOUT`) buckets past a working-set estimate go back [read]. Low on pages, the page daemon calls `uma_reclaim(TRIM)` at most every 10 s; severely low, the "uma" thread runs `DRAIN_CPU`, at most once a second, binding itself to each core in turn (`sched_bind`) to empty its buckets [read].
- **Haiku:** an empty slab is kept while `empty_count < pressure`, the slabs created recently [read]. A low-memory handler at three levels empties every core's magazines (one core walks them all, under a write lock) and frees empty slabs: down to `pressure / 2 + 1`, then 0 [read]. The low-resource manager polls every 3 s, 0.5 s when low [read].
- **illumos (Bonwick):** an empty slab goes back at once [read]. Every 15 s magazines unused for two periods are reaped; `kmem_reap` also runs when free memory falls below `lotsfree` [read].
- **Asterinas:** 4 empty slabs added when growing, cut back to 4 past 16; no pressure hook, per-core caches never drained from elsewhere [read]. **frigg:** never gives slabs back [read].
- **Ours:** Linux's number, counting only empty slabs, on their own list, used after the partly used: a cache hovering at a slab's edge then never goes back and forth to the buddy [inf]. Out of pages, the buddy asks registered reclaimers (Linux's shrinkers) before failing, as FreeBSD and Haiku, and the slab gives back every magazine and empty slab. No timer: idle costs nothing [inf].

## memset, memcpy, memmove, memcmp

- **Required:** GCC: "GCC requires the freestanding environment provide memcpy, memmove, memset and memcmp" [read]; Clang says the same of the first three [read]. The kernel has none; Clang calls `memset` for large zeroed structs.
- **Linux:** `memcpy` is `rep movsb` when the CPU has FSRM, else an 8-bytes-at-a-time loop; `memset` is `rep stosb` with FSRS [read].
- **Zen 4:** has ERMS and FSRM [read, a 7950X CPUID dump]. But on Zen 3 and 4, `rep movsb` drops to about 4 GB/s against about 111 GB/s when source and destination are a little apart within a page, and is slow backwards (glibc bug 30994) [read, through summaries]. Xen turned `rep movsb` off for these CPUs in Jan 2026 and uses `rep movsq` [read]. Linux has no such quirk [read].

## What we have now

- `boot/` copies and checks Limine's memory map (at most 512 regions, typed) and its direct-map offset (`docs/architecture/boot.md`).
- `arch/page.h` names the page size and the start of the top half; the linker script puts code, read-only data and data on separate pages.
- Everything is static: the hand-over and the symbols' room (about 94 KB), the screen's grids (about 4 MiB of `.bss`).

## The plan

**What it costs:** per-page data grows with RAM (aim: 64 bytes a page or less, 1.6%, as Linux and Asterinas); the buddy's work grows with the order, at most 11 steps; a small allocation is a pop from the core's magazine. Idle costs nothing: no background thread, no timer [inf].

**Order of building:**
- **lib's mem functions first:** `memset`, `memcpy`, `memmove`, `memcmp` in C with `rep stosb` and `rep movsq` (Xen's choice for Zen 3 and 4) and tails; `memmove` copying backwards with plain words. Tested on Windows against simple byte loops [inf].
- **An early allocator:** pages taken straight from the memory map's usable regions, as Linux's memblock, for the page tables and the per-page array before the buddy exists; what it took is recorded and handed to the buddy as used [inf].
- **Our own page tables**, switched to once:
  - 4-level: 64 TiB of direct map is hundreds of times what a desktop board holds [inf]; 5-level would add a step to every TLB miss.
  - Asterinas's layout: the direct map at `ffff800000000000` (64 TiB), a vmalloc area at `ffffc00000000000` (32 TiB, for later), the per-page array at `ffffe00000000000` (1 TiB), the kernel at `ffffffff80000000`.
  - The direct map of RAM only, as Linux: 1 GiB pages where aligned, then 2 MiB, then 4 KiB; never executable; global.
  - The kernel's code read and execute, read-only data read, data read and write; never both write and execute.
  - Linux's PAT table; the framebuffer mapped write-combining, outside the direct map.
  - NX, SMEP, SMAP, UMIP and PGE turned on; no page-table isolation, as AMD is not affected; PCID with processes (`docs/architecture/pcid.md`).
  - All 256 top-level kernel entries created at boot, so every process shares them (Managarm, Asterinas): 1 MiB.
- **The buddy allocator:** orders 0-10, as Linux; one free list per order; per-page data in the virtual array; merging stops at region edges. The first 1 MiB never handed out (Linux). No zones: high memory first, memory below 4 GiB kept for devices that need it, asked for by a flag (Managarm). Limine's reclaimable memory joins once the hand-over is copied and our tables are live.
- **Always-on checks:** a page's state (free, used) checked on every free, panicking on a double or bad free, as Haiku and Asterinas: one compare [inf].
- **Zeroed when asked;** pages for user space always zeroed (phase 4). `init_on_alloc` as a setting, on by default, for under 1% [inf].
- **Per-core caches** in front, as Linux's for orders 0-3, with one core until phase 3 starts the rest: a per-core array from the start, so nothing changes then [inf].
- **The slab:** Linux's classes (8 B to 8 KiB, 96, 192); bigger goes to the buddy. Per-core magazines (Bonwick, Linux's sheaves) with interrupts off. The free pointer XORed and the order shuffled, from the start. Empty slabs back to the buddy past Linux's `min_partial`; out of pages, the buddy asks the slab for its magazines and empty slabs. `kmalloc`/`kfree` as the heap.
- **Later, on the roadmap:** KASLR of the regions and the kernel once there is a random source (phase 3, RDSEED); TLB shootdowns with the cores (phase 3); separate caches for user-chosen sizes with system calls (phase 4).

**Tests:** on Windows, the mem functions against byte loops at every size and offset to 256; the buddy over a fake memory map in a test buffer (split, merge, holes, the 1 MiB, double frees caught); the page-table builder writing into test memory and a walker reading it back (sizes, permissions, no write-and-execute); the slab's classes, alignments and freeing. In QEMU, a boot test that fills memory, frees it and checks the free count returns, and a stress run printing the memory stats (the milestone).
