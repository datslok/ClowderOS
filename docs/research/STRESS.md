# Stress tests and memory stats

How to stress the kernel's allocators (the buddy, the slab, vmalloc, `ioMap`) on Windows and in QEMU, and how to report memory in Linux's words: from Linux, FreeBSD, Haiku, Managarm, Asterinas and mimalloc. Written Nov 26, 2026, before the code; the plan for phase 2's stress-test step and its milestone, memory stats on screen.

Tags: **[read]** is stated in a source, **[inf]** is our inference.

## Sources

- Linux (github.com/torvalds/linux, master): `lib/test_vmalloc.c`, `tools/testing/selftests/mm/test_vmalloc.sh`, `lib/tests/slub_kunit.c`, `lib/test_meminit.c`, `mm/page_alloc.c`, `mm/Kconfig.debug`, `include/linux/poison.h`, `lib/Kconfig.kfence`, `tools/testing/memblock`, `drivers/gpu/drm/tests/drm_buddy_test.c`; `fs/proc/meminfo.c`, `mm/show_mem.c`, `mm/vmstat.c`, `mm/slab_common.c`, `mm/slub.c`, `mm/vmalloc.c`, `mm/mm_init.c`, `mm/hugetlb.c`, `arch/x86/mm/pat/set_memory.c`, `arch/x86/include/asm/dma.h`, `Documentation/filesystems/proc.rst`, `Documentation/ABI/testing/sysfs-kernel-slab`; docs.kernel.org `dev-tools/kfence.html`, `dev-tools/kasan.html`; Brendan Jackman, "mm: KUnit tests for the page allocator" (RFC, Feb 2025, lkml.iu.edu/hypermail/linux/kernel/2502.3/05649.html).
- FreeBSD (github.com/freebsd/freebsd-src, main): `sys/vm/uma_dbg.c`, `sys/vm/uma_core.c`, `tools/test/stress2/README`, `default.cfg`, `usr.bin/vmstat/vmstat.c`.
- Haiku (github.com/haiku/haiku, master): `build/config_headers/kernel_debug_config.h`, `src/tests/system/kernel/slab/Slab.cpp`, `src/system/kernel/slab/Slab.cpp`, `src/system/kernel/vm/vm_debug.cpp`.
- Managarm: `frigg/tests/slab.cpp`, `frigg/tests/poisoning.hpp`. Asterinas 0.18: `ostd/src/mm/frame/test.rs`, `osdk-frame-allocator/src/test.rs`.
- mimalloc (github.com/microsoft/mimalloc): `test/test-stress.c`.

## How others stress their allocators

- **Linux's vmalloc test** (`lib/test_vmalloc.c`), a module run at load: 13 cases, each looped `test_loop_count` = 1,000,000 times by default; among them fixed size, filling the area then freeing every other range and refilling the holes, about 15,000 live ranges at once, random sizes of 1-100 pages, random alignments [read]. Each worker shuffles its case order; a `Summary:` line a case gives passed, failed, expected failures and µs a run [read]. The selftest script's smoke mode runs 10,000 loops 10 times; its stress mode one thread a CPU, 20 repeats [read].
- **Linux's slab tests** (`slub_kunit.c`) plant corruption and expect the exact number of errors the checks report: a red zone overwritten at byte 64 of a 64 B object, 2 errors; a free list's pointer corrupted, 3 [read].
- **Linux's meminit test** fills memory with garbage (`0x09A7BA9E`), frees it, allocates again and checks it zeroed: every page order, kmalloc and vmalloc at 1 B to 512 KiB, caches of 8 B to 4 KiB [read].
- **No buddy stress in Linux:** a KUnit test for the page allocator was an RFC in Feb 2025; the advice was to build `page_alloc.c` in user space, as `tools/testing/memblock` builds the real `memblock.c` over a `malloc`ed block [read]. The buddy checks each page's state on free and on allocation (`bad_page`, "BUG: Bad page state") [read].
- **Linux's poison values** (`poison.h`): freed slab objects 0x6b, in use 0x5a, end 0xa5, red zones 0xbb and 0xcc, freed pages 0xaa (`page_poison=1`) [read]. KFENCE samples one allocation every 100 ms into 255 guarded slots; KASAN shadows every byte at 1/8 of memory [read].
- **FreeBSD's UMA** with `INVARIANTS` fills each freed item with `0xdeadc0dedeadc0de` and checks it on the next allocation, panicking "Memory modified after free"; a bitset a slab catches duplicate allocations and frees, unaligned and out-of-range frees [read]. stress2 holds about 700 system-level tests, 2 minutes each by default, 3 days for a full run [read].
- **Haiku:** `PARANOID_KERNEL_FREE` fills freed memory with `0xdeadbeef` and checks double frees; `PARANOID_HEAP_VALIDATION` checks the whole heap after each operation ("slow!"); its slab's user-space test only traces, with no checks [read].
- **Managarm and Asterinas** test at smoke level: three fixed slab cases (frigg, gtest), and frame tests run in the kernel under QEMU by `#[ktest]`, with no loops or randomness [read].
- **drm's buddy test** (a buddy for GPU memory) prints its random seed so a failure can be replayed; its fragmentation case uses 65,536 blocks [read].
- **mimalloc's stress test:** 32 threads, fixed seeds a thread, a quarter of the blocks freed by another thread, 1% of them 100 times larger; each block filled with a pattern from its index, checked on free [read].

## Linux's memory stats

- **The boot line** (`mem_init_print_info`, `mm/mm_init.c`): `Memory: %luK/%luK available (%luK kernel code, %luK rwdata, %luK rodata, %luK init, %luK bss, %luK reserved, %luK cma-reserved)`, free pages over all RAM, the image's sections, and reserved = RAM - managed - CMA [read].
- **`/proc/meminfo`** (0444): a label padded to 16 columns, the value in kB right-aligned in 8, then ` kB` (`show_val_kb`) [read]. MemTotal is managed RAM (`totalram_pages`), MemFree the free pages; MemAvailable adds half the page cache and reclaimable slab, less the low watermarks; Slab = SReclaimable + SUnreclaim; VmallocTotal is the area, VmallocUsed vmalloc's pages, VmallocChunk always 0 [read]. x86 adds DirectMap4k, DirectMap2M, and DirectMap1G with 1 GiB pages [read].
- **`/proc/buddyinfo`** (0444): `Node %d, zone %8s ` then `%6lu ` a free block count for each order 0-10, populated zones only. x86-64's zones: DMA below 16 MiB, DMA32 to 4 GiB, Normal above [read].
- **`/proc/slabinfo`** (0400): `slabinfo - version: 2.1`, then `%-17s %6lu %6lu %6u %4u %4d` (name, active objects, objects, size, objects a slab, pages a slab), ` : tunables %4u %4u %4u` (0 in SLUB), ` : slabdata %6lu %6lu %6lu` [read].
- **`/proc/vmallocinfo`** (0400): `0x%p-0x%p %7ld` (start, end, bytes with the guard page), the caller, `pages=`, `phys=` and ioremap or vmalloc [read].
- **FreeBSD's `vmstat -z`:** a zone a row, size, limit, used, free, requests, failures, sleeps, cross-domain frees; Haiku's `slabs` debugger command lists each cache's size, usage and objects [read].

## For us

- **What exists:** three random tests against a model, each with a fixed seed: the red-black tree, the vmalloc area (20,000 steps over 256 pages) and the slab's shuffle; every double and bad free caught in the buddy, slab, vmalloc and `ioMap`; `init_on_alloc` zeroes every page. Missing: a long mixed run over each allocator, a run on real pages, and any view of what is used [inf].
- **On Windows,** the allocators' own code over fake memory, as Linux's memblock tests: random operations against a model of live blocks, every rule checked after each (no overlap, alignment, free plus used = total, everything merged back at the end), a fixed seed in the test [inf]. 100,000 steps each, Linux's smoke scale; measured with `--times` [inf].
- **A pattern from the address:** each word of a block written as its address XOR a key and checked on free, so a wrong address shows where mimalloc's index pattern would not [inf]. The key is drawn afresh for each block: with one key, two overlapping blocks write the same bytes where they meet, and the overlap passes (found writing the tests). vmalloc's pages are patterned only in their first and last 8 bytes, as it never writes inside a page; its model holds every physical page instead.
- **In QEMU,** on real pages: every free page taken, in every order, written through the direct map, checked and given back, the counts as before; then mixed `kmalloc` and `vmalloc` [inf]. Seconds long, as boot tests are.
- **The stats** kept as counters the allocators update, one add a change, so reading them costs nothing extra and the later `/proc` files print the same numbers [inf]. Linux's zones fit our pools: the low pool DMA32, the upper Normal [inf].

## What it costs

- **The stress tests** run only in tests: nothing in the kernel's normal boot [inf].
- **The counters:** one add or subtract an allocation or free; nothing when idle [inf].
