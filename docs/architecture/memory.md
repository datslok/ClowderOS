# Memory

Covers: `src/lib/memory.c`, `src/lib/memory.h`, `src/mm/`, `src/arch/paging.h`

How the kernel handles memory. So far: the four functions every C compiler expects, the early allocator, and the kernel's own page tables with the direct map, built but not yet switched to. Why each choice: `docs/research/MEMORY.md`.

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
- **At boot:** `kernelMain` sets it up after the screen console and logs the free memory above 1 MiB (`boot: early allocator: N MiB above 1 MiB`), which the boot test expects.
- **Page-table pages:** `earlyPageTableMemory` hands them out one at a time, zeroed through the loader's direct map, for `mm/page_table.c`.

## The layout

`mm/layout.h`, as Asterinas lays out the kernel's half (4-level paging):

| Area | Start | Size |
|---|---|---|
| The direct map: physical `p` at `DIRECT_MAP_START + p` | `ffff800000000000` | 64 TiB |
| vmalloc: scattered pages made contiguous, device memory (later) | `ffffc00000000000` | 32 TiB |
| The per-page array (later) | `ffffe00000000000` | 1 TiB |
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
- **Pages:** up to 1 GiB when the CPU has them (`cpuHas1GPages`, CPUID 0x80000001 EDX bit 26, in `arch/cpu.h`), else 2 MiB. QEMU's default CPU has no 1 GiB pages, so the boot test runs the 2 MiB path; Zen 4 has them.
- **Limit:** RAM past 64 TiB is refused (`-ERANGE`).
- **At boot:** `kernelMain` builds the kernel's top table and the direct map into it, reads back the physical address of the hand-over's copy (in the kernel's own RAM), and logs `boot: direct map: N MiB in K KiB of tables, pages up to ...`; the boot test expects the line. QEMU's 256 MiB took 36 KiB of tables. A failure panics. The tables are not switched to yet: the kernel's own image comes first (stage 3).
