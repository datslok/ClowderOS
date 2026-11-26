# Memory

Covers: `src/lib/memory.c`, `src/lib/memory.h`, `src/mm/early.c`, `src/mm/early.h`

How the kernel handles memory. So far: the four functions every C compiler expects, and the early allocator. Why each choice: `docs/research/MEMORY.md`.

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
