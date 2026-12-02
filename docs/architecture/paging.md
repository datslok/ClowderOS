# The kernel's page tables

Covers: `src/mm/page_table.c`, `src/mm/page_table.h`, `src/mm/direct_map.c`, `src/mm/direct_map.h`, `src/mm/kernel_image.c`, `src/mm/kernel_image.h`, `src/mm/io_map.c`, `src/mm/io_map.h`, `src/arch/paging.h`, `src/arch/sections.h`

The page tables the kernel builds for itself and runs on: building and changing them, the direct map, the kernel's own image with each section's rights, device memory, and the switch onto them. The rest of memory: `memory.md`. Why each choice: `docs/research/MEMORY.md`.

## Page tables

`mm/page_table.c` builds and reads x86-64's 4-level tables; the entry bits are in `arch/paging.h` (Intel SDM vol. 3, 4.5). Tests: `tests/page_table_test.c`, on fake physical pages (`tests/page_table_helpers.c`).

- **Where tables come from:** a `struct PageTableMemory`: a zeroed page and its physical address, where the kernel reaches a physical page, and a table given back (none at boot). At boot the early allocator and the loader's direct map, from the buddy once it is up (`KernelMemory.tables`); in the tests a buffer that stops the test when asked to reach a page that is not one of its tables (a huge page followed as a table) or a freed one.
- **Mapping:** `pageTableMap(memory, root, virtual, physical, size, flags, largestPage)` takes, piece by piece, the largest page (1 GiB, 2 MiB, 4 KiB) up to `largestPage` that both addresses' alignment and the size left allow. Leaves get the caller's bits plus present, accessed and dirty (so the CPU never writes them, as Linux's kernel mappings); tables above them are present and writable only, so the leaf alone decides. Cores mapping at once never share a leaf (their ranges differ) but may share a table above; a missing one is hooked in by compare-exchange, and a core that loses gives its new table back and uses the winner's, as Linux's `__pte_alloc_kernel` re-checks under its lock (`tests/page_table_cores_test.c`).
- **Refused:** `-EINVAL` for addresses or sizes not page-aligned, ranges not canonical or wrapping, physical addresses past 52 bits, flags holding address or huge bits, a bad largest page; `-EEXIST` over a mapped page or inside a huge one; `-ENOMEM` from the memory. On an error the pages mapped before it stay mapped.
- **One page repeated:** `pageTableMapRepeated` maps a range of any size to one 4 KiB page, read-only (writable is `-EINVAL`): whole aligned 2 MiB and 1 GiB pieces point to one shared table a level, made on first use, so it costs at most two tables beyond those above. Entries to a shared table carry `PAGE_SHARED_TABLE` (bit 9, left to software), which code freeing tables must respect; every entry of one is present, so mapping below it is `-EEXIST`. For the per-page array's gaps.
- **Unmapping:** `pageTableUnmap` clears every page in a range, holes skipped; the tables stay, as Linux's `vunmap`, until a huge page replaces an empty one (`vmalloc.md`). A range cutting a huge page or reaching a shared table is `-EINVAL`, checked whole first, so nothing changes. The TLB flush: `vmalloc.md`.
- **Changing rights:** `pageTableChange`, Linux's `change_page_attr_set_clr`, sets then clears `PAGE_WRITE` and `PAGE_NO_EXECUTE` on every page of a range, the rest of each entry kept; any other bit is `-EINVAL`, a hole `-EFAULT`. It shares unmapping's walk (each leaf keeps some bits and gains others; unmapping keeps none and skips holes), so it too is checked whole first and refuses a range cutting a huge page: Linux would split it, and nothing asks that yet. The caller flushes the TLB.
- **Reading:** `pageTableTranslate` walks to the leaf: the physical address, the page's size, its bits (a huge page's bit 12 is a flag, PAT, not address).

## The direct map

`mm/direct_map.c` maps RAM only, as Linux: usable memory, the loader's reclaimable memory, the kernel and its modules. Not ACPI's tables, the framebuffer or other device memory: a hole may be device memory, and one page under two memory types is undefined. ACPI's tables get their own mappings, read-only, through `ioMap` (`acpi.md`). Tests: `tests/direct_map_test.c`.

- **Joined:** touching RAM regions of different types are joined first, so a 1 GiB page may span them; each run is cut inward to whole pages.
- **Bits:** writable, global, never executable.
- **Pages:** up to 1 GiB when the CPU has them (`cpuHas(CPU_1G_PAGES)`, CPUID 0x80000001 EDX bit 26, in `arch/cpu.h`), else 2 MiB. QEMU's default CPU has no 1 GiB pages, so `boot-test` runs the 2 MiB path and `boot-cpu-max-test` the 1 GiB one; Zen 4 has them.
- **Limit:** RAM past 64 TiB is refused (`-ERANGE`).

## The kernel's image

`mm/kernel_image.c` maps the kernel into its own tables, each kind of section with its own rights, as Linux's `mark_rodata_ro`: code read and execute, read-only data read, data and `.bss` read and write, all global, never writable and executable at once. The bounds come from the linker script (`arch/sections.h`), page-aligned; the physical address is the loader's base plus the offset, as Limine places the image in one piece. Pages up to 2 MiB where both addresses allow. Tests: `tests/kernel_image_test.c` (walked page by page: no page writable and executable).

- **Read-only after init,** Linux's `__ro_after_init`: data marked `RO_AFTER_INIT` (`arch/sections.h`) goes to `.data..ro_after_init`, which the linker script puts first in the data, pages of its own up to `kernelRoAfterInitEnd`. It is mapped writable but apart from the rest of the data, so no huge page holds both; once the boot has written it, `memoryProtectAfterInit` takes its write right away (`pageTableChange`), flushes the TLB, reads it back and logs `boot: read-only after init: 8 KiB write-protected`, as Linux's `mark_rodata_ro`. It holds the interrupt table (`interrupts.md`), a page of its own, and the #MC's handler pointer (`mce.md`) on the next.

- **The boot stack's guard:** one page of `.bss` is left unmapped, below the kernel's own 16 KiB boot stack (Linux's `THREAD_SIZE` on x86-64), so an overflow faults instead of writing over the data below.
- **Refused:** `-EINVAL` for bounds not page-aligned, out of order or below the base, or a guard not on a page of the data past the part read-only after init.

## Device memory

`mm/io_map.c` maps device memory into the vmalloc area with its flags, as Linux's `ioremap_prot`: the screen, ACPI's tables and devices' registers. The flags are a memory type and `PAGE_WRITE` where the kernel writes (the screen; registers, uncached through `memoryMapRegisters` in `init/memory.h`, as the xAPIC's page and the IOAPICs' windows; not firmware's tables, which are read-only and write-back); never executable, global; the whole pages around the range, the address returned pointing at the range itself. Tests: `tests/io_map_test.c`.

- **Memory types:** Linux's PAT layout (`PAT_LAYOUT` in `arch/paging.h`): 0 WB, 1 WC, 2 UC-, 3 UC, 4 WB, 5 WP, 6 UC-, 7 WT. The four the kernel uses are slots 0-3, picked by write-through and cache-disable alone (`PAGE_TYPE_*`), so the same bits work in 4 KiB and huge pages, whose PAT bits sit in different places. The register is loaded with the switch (below).
- **Placing:** a mapping of 2 MiB or more keeps its physical address's place within 2 MiB, so huge pages fit, as Linux aligns large ioremaps; a smaller one takes the lowest free page. An unmapped guard page follows each.
- **Addresses** from the vmalloc area's allocator once the slab is up; before it, from a cursor whose mappings the area then takes over (`vmalloc.md`).
- **Refused:** `-EINVAL` for a size of 0, a wrapping range or an unknown type; `-ENOMEM` when the area is used up or the cursor has made 8 mappings. A mapping failing part way is undone.
- **`ioUnmap`** takes a mapping back, Linux's `iounmap`: unmapped, flushed, then its range freed; anything ioMap did not hand out panics (`vmalloc.md`).

## The switch

`kernelMain` then moves to the kernel's own boot stack (`cpuSwitchStack`): it lies in the kernel's `.bss`, at the same address in the loader's tables and ours, while the loader's stack lies in the loader's direct map, which our tables need not hold at the same place. There `kernelMainOnOwnStack` calls `memorySwitch`, which in order:

- **Panics without no-execute or PAT,** as every entry of the tables uses the no-execute bit, reserved and faulting without it; then turns on EFER's no-execute bit.
- **Loads Linux's PAT** (`cpuLoadPat`), as FreeBSD's `pmap_init_pat`: caching off, caches and TLB emptied, the register written, emptied again, caching back on.
- **Loads the tables** (CR3), then CR0's write protection (the kernel too obeys read-only pages), then CR4's global pages, SMEP, SMAP and UMIP where the CPU has them (`cpuHas`). No page-table isolation: AMD is not affected by Meltdown.
- **Points the hand-over into the new tables:** the framebuffer's address and the direct map's offset.

It draws and logs nothing: the screen's old address lies in the loader's direct map, unmapped now, until `kernelMainOnOwnStack` moves the screen console (`consoleMoveScreen`) by the distance between the two addresses. Then `memoryLogSwitch` logs `boot: page tables: switched; no-execute, write protection, global pages on` (QEMU's default CPU; `..., SMEP, SMAP, UMIP on` with `--cpu max`). A planted skip of the console's move faults at the next line drawn: QEMU resets and closes, which the boot test reports.
