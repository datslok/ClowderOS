# Memory

Covers: `src/lib/memory.c`, `src/lib/memory.h`, `src/mm/`, `src/arch/paging.h`, `src/arch/sections.h`, `src/init/memory.c`, `src/init/memory.h`

How the kernel handles memory. So far: the four functions every C compiler expects, the early allocator, the kernel's own page tables (the direct map, the kernel's image, the screen), which it runs on, and the per-page array. Why each choice: `docs/research/MEMORY.md`.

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

- **What it keeps:** the usable regions of the checked memory map (`boot/check.c`: sorted, page-aligned, not overlapping), less everything below 1 MiB, which is never handed out. Loader-reclaimable memory is not among them: it holds the page tables in use until ours are live.
- **What was taken:** a sorted list of ranges, at most 128 (`EARLY_MAX_TAKEN`); a range touching a neighbour joins it, so allocations next to each other take one entry.
- **Top down:** `earlyMemoryAllocate(early, size, alignment, &address)` takes whole pages at a multiple of the alignment (a power of two, at least a page), as high as they fit, scanning each usable region's gaps from the top. Memory below 4 GiB so stays for devices that need it.
- **Exact:** the pages an alignment skips stay free, and a later allocation fits in them. Nothing is ever given back: the buddy allocator takes over what is left.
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

- **Where tables come from:** a `struct PageTableMemory`, two functions: a zeroed page and its physical address, and where the kernel reaches a physical page. At boot the early allocator and the loader's direct map; in the tests a buffer that stops the test when asked to reach a page that is not one of its tables (a huge page followed as a table).
- **Mapping:** `pageTableMap(memory, root, virtual, physical, size, flags, largestPage)` takes, piece by piece, the largest page (1 GiB, 2 MiB, 4 KiB) up to `largestPage` that both addresses' alignment and the size left allow. Leaves get the caller's bits plus present, accessed and dirty (so the CPU never writes them, as Linux's kernel mappings); tables above them are present and writable only, so the leaf alone decides.
- **Refused:** `-EINVAL` for addresses or sizes not page-aligned, ranges not canonical or wrapping, physical addresses past 52 bits, flags holding address or huge bits, a bad largest page; `-EEXIST` over a mapped page or inside a huge one; `-ENOMEM` from the memory. On an error the pages mapped before it stay mapped.
- **Reading:** `pageTableTranslate` walks to the leaf: the physical address, the page's size, its bits (a huge page's bit 12 is a flag, PAT, not address).

## The direct map

`mm/direct_map.c` maps RAM only, as Linux: usable memory, the loader's reclaimable memory, the kernel and its modules. Not ACPI's tables, the framebuffer or other device memory: a hole may be device memory, and one page under two memory types is undefined. ACPI's tables get their own mapping with the device memory (phase 3). Tests: `tests/direct_map_test.c`.

- **Joined:** touching RAM regions of different types are joined first, so a 1 GiB page may span them; each run is cut inward to whole pages.
- **Bits:** writable, global, never executable.
- **Pages:** up to 1 GiB when the CPU has them (`cpuHas(CPU_1G_PAGES)`, CPUID 0x80000001 EDX bit 26, in `arch/cpu.h`), else 2 MiB. QEMU's default CPU has no 1 GiB pages, so `boot-test` runs the 2 MiB path and `boot-cpu-max-test` the 1 GiB one; Zen 4 has them.
- **Limit:** RAM past 64 TiB is refused (`-ERANGE`).

## The per-page array

`mm/page_array.c` keeps one record (`struct Page`) for each 4 KiB page of RAM, page number `n` at `PAGE_ARRAY_START + n * sizeof(struct Page)`, as Linux's vmemmap and Asterinas: a lookup is a multiply and an add. The record is 64 bytes at most (a `static_assert`); for now it holds the page's state only, and the buddy and the slab add their fields. Tests: `tests/page_array_test.c`.

- **Only RAM's records mapped:** the RAM kinds are the direct map's (`directMapHolds`); touching regions are one run (`directMapNextRun`, shared with the direct map). Array pages holding no RAM record stay unmapped, so the memory map's holes cost nothing and the array's cost grows with RAM alone.
- **2 MiB pages** where a run's records fill an aligned 2 MiB piece (128 MiB of RAM at 64 bytes a record), as Linux's huge vmemmap, for fewer TLB misses; else 4 KiB pages, and 4 KiB ones when memory cannot give a 2 MiB piece. Writable, global, never executable; RAM past the direct map's 64 TiB is refused (`-ERANGE`).
- **States:** `PAGE_RESERVED` for each whole page of RAM until the buddy takes over; `PAGE_ABSENT` (zero) for the holes' records on the same array pages. Runs sharing an array page map and clear it once, so a later run keeps the records before it.
- **At boot:** `memoryStartPages`, right after the switch, on the kernel's own tables: the array's pages come from the early allocator, aligned to their size; the record of the kernel's first page is read back. It logs `boot: page array: 64 KiB for 249 MiB of RAM, 1 B a page` in QEMU.

## The kernel's image

`mm/kernel_image.c` maps the kernel into its own tables, each kind of section with its own rights, as Linux's `mark_rodata_ro`: code read and execute, read-only data read, data and `.bss` read and write, all global, never writable and executable at once. The bounds come from the linker script (`arch/sections.h`), page-aligned; the physical address is the loader's base plus the offset, as Limine places the image in one piece. Pages up to 2 MiB where both addresses allow. Tests: `tests/kernel_image_test.c` (walked page by page: no page writable and executable).

- **The boot stack's guard:** one page of `.bss` is left unmapped, below the kernel's own 16 KiB boot stack (Linux's `THREAD_SIZE` on x86-64), so an overflow faults instead of writing over the data below.
- **Refused:** `-EINVAL` for bounds not page-aligned, out of order or below the base, or a guard not on a page inside the data.

## Device memory

`mm/io_map.c` maps device memory into the vmalloc area with its memory type, as Linux's `ioremap`: the screen now, MMIO and ACPI's tables in phase 3. Writable, never executable, global; the whole pages around the range, the address returned pointing at the range itself. Tests: `tests/io_map_test.c`.

- **Memory types:** Linux's PAT layout (`PAT_LAYOUT` in `arch/paging.h`): 0 WB, 1 WC, 2 UC-, 3 UC, 4 WB, 5 WP, 6 UC-, 7 WT. The four the kernel uses are slots 0-3, picked by write-through and cache-disable alone (`PAGE_TYPE_*`), so the same bits work in 4 KiB and huge pages, whose PAT bits sit in different places. The register is loaded with the switch (below).
- **Placing:** a mapping of 2 MiB or more keeps its physical address's place within 2 MiB, so huge pages fit, as Linux aligns large ioremaps; a smaller one takes the next page. An unmapped guard page follows each.
- **For now a cursor** that only moves up: the boot's few mappings last. The vmalloc area's allocating and freeing replaces it (the roadmap, phase 2).
- **Refused:** `-EINVAL` for a size of 0, a wrapping range or an unknown type; `-ENOMEM` when the area is used up.

## At boot

`memoryStart` (`init/memory.c`), called by `kernelMain` after the screen console, panics on any failure, as the kernel cannot run on without its tables. The boot test expects each line:

- **The early allocator** over the memory map: `boot: early allocator: N MiB above 1 MiB`.
- **The kernel's top table,** then into it, through the loader's direct map:
  - the direct map, read back at the hand-over copy's physical address (`boot: direct map: 249 MiB, pages up to 2 MiB` in QEMU);
  - the kernel's image, read back at its code, read-only data and boot stack, the guard page checked unmapped (`boot: kernel image: 32 KiB code, 44 KiB read-only, 4256 KiB data; ...`);
  - the screen, write-combining: Limine's address lies in Limine's direct map, ours holds only RAM (`boot: screen mapped: 4000 KiB write-combining at ffffc00000000000`).
- **The tables' cost:** `boot: page tables: 68 KiB, not yet switched to` in QEMU.

## The switch

`kernelMain` then moves to the kernel's own boot stack (`cpuSwitchStack`): it lies in the kernel's `.bss`, at the same address in the loader's tables and ours, while the loader's stack lies in the loader's direct map, which our tables need not hold at the same place. There `kernelMainOnOwnStack` calls `memorySwitch`, which in order:

- **Panics without no-execute or PAT,** as every entry of the tables uses the no-execute bit, reserved and faulting without it; then turns on EFER's no-execute bit.
- **Loads Linux's PAT** (`cpuLoadPat`), as FreeBSD's `pmap_init_pat`: caching off, caches and TLB emptied, the register written, emptied again, caching back on.
- **Loads the tables** (CR3), then CR0's write protection (the kernel too obeys read-only pages), then CR4's global pages, SMEP, SMAP and UMIP where the CPU has them (`cpuHas`). No page-table isolation: AMD is not affected by Meltdown.
- **Points the hand-over into the new tables:** the framebuffer's address and the direct map's offset.

It draws and logs nothing: the screen's old address lies in the loader's direct map, unmapped now, until `kernelMainOnOwnStack` moves the screen console (`consoleMoveScreen`) by the distance between the two addresses. Then `memoryLogSwitch` logs `boot: page tables: switched; no-execute, write protection, global pages on` (QEMU's default CPU; `..., SMEP, SMAP, UMIP on` with `--cpu max`). A planted skip of the console's move faults at the next line drawn: QEMU resets and closes, which the boot test reports.
