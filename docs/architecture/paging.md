# The kernel's page tables

Covers: `src/mm/page_table.c`, `src/mm/page_table.h`, `src/mm/direct_map.c`, `src/mm/direct_map.h`, `src/mm/kernel_image.c`, `src/mm/kernel_image.h`, `src/mm/io_map.c`, `src/mm/io_map.h`, `src/mm/mtrr.c`, `src/mm/mtrr.h`, `src/mm/kernel_mtrr.c`, `src/mm/kernel_mtrr.h`, `src/arch/paging.h`, `src/arch/sections.h`

The page tables the kernel builds for itself and runs on: building and changing them, the direct map, the kernel's own image with each section's rights, device memory, and the switch onto them. The rest of memory: `memory.md`. Why each choice: `docs/research/MEMORY.md`.

## Page tables

`mm/page_table.c` builds and reads x86-64's 4-level tables; the entry bits are in `arch/paging.h` (Intel SDM vol. 3, 4.5). Tests: `tests/page_table_test.c`, on fake physical pages (`tests/page_table_helpers.c`).

- **Where tables come from:** a `struct PageTableMemory`: a zeroed page and its physical address, where the kernel reaches a physical page, and a table given back (none at boot). At boot the early allocator and the loader's direct map, from the buddy once it is up (`KernelMemory.tables`); in the tests a buffer that stops the test when asked to reach a page that is not one of its tables (a huge page followed as a table) or a freed one.
- **Mapping:** `pageTableMap(memory, root, virtual, physical, size, flags, largestPage)` takes, piece by piece, the largest page (1 GiB, 2 MiB, 4 KiB) up to `largestPage` that both addresses' alignment and the size left allow. Leaves get the caller's bits plus present, accessed and dirty (so the CPU never writes them, as Linux's kernel mappings); tables above them are present and writable, so the leaf alone decides, and in the user half also carry the user bit, which the CPU wants at every level (Linux's `_PAGE_TABLE`; the kernel half's lack it, `_KERNPG_TABLE`). Cores mapping at once never share a leaf (their ranges differ) but may share a table above; a missing one is hooked in by compare-exchange, and a core that loses gives its new table back and uses the winner's, as Linux's `__pte_alloc_kernel` re-checks under its lock (`tests/page_table_cores_test.c`).
- **Refused:** `-EINVAL` for addresses or sizes not page-aligned, ranges not canonical or wrapping, physical addresses past 52 bits, flags holding address or huge bits, a bad largest page; `-EEXIST` over a mapped page or inside a huge one; `-ENOMEM` from the memory. On an error the pages mapped before it stay mapped.
- **One page repeated:** `pageTableMapRepeated` maps a range of any size to one 4 KiB page, read-only (writable is `-EINVAL`): whole aligned 2 MiB and 1 GiB pieces point to one shared table a level, made on first use, so it costs at most two tables beyond those above. Entries to a shared table carry `PAGE_SHARED_TABLE` (bit 9, left to software), which code freeing tables must respect; every entry of one is present, so mapping below it is `-EEXIST`. For the per-page array's gaps.
- **Unmapping:** `pageTableUnmap` clears every page in a range, holes skipped; the tables stay, as Linux's `vunmap`, until a huge page replaces an empty one (`vmalloc.md`). A range cutting a huge page or reaching a shared table is `-EINVAL`, checked whole first, so nothing changes. The TLB flush: `vmalloc.md`.
- **Changing rights:** `pageTableChange`, Linux's `change_page_attr_set_clr`, sets then clears `PAGE_WRITE` and `PAGE_NO_EXECUTE` on every page of a range, the rest of each entry kept; any other bit is `-EINVAL`, a hole `-EFAULT`. It shares unmapping's walk (each leaf keeps some bits and gains others; unmapping keeps none and skips holes), so it too is checked whole first and refuses a range cutting a huge page: Linux would split it, and nothing asks that yet. The caller flushes the TLB.
- **Reading:** `pageTableTranslate` walks to the leaf: the physical address, the page's size, its bits (a huge page's bit 12 is a flag, PAT, not address).
- **For address spaces** (`address-spaces.md`): `pageTablePrepareTop` hooks a table under every top-level entry a range touches (the boot runs it over the vmalloc area, Linux's `preallocate_vmalloc_pages`: 64 pages, 256 KiB), so the kernel half's top entries never change after boot; `pageTableCopyKernelHalf` copies those 256 entries into a new root (`pgd_ctor`); `pageTableRelease` clears a user range's pages and each table whose whole reach lies between a floor and a ceiling (`unmap_page_range`, `free_pgtables`), handing each over with an address for the flush, so the caller frees them once no TLB reaches them (a huge page the range cuts stays); `pageTableFreeUserHalf` is that over the whole user half, freeing as it goes, the kernel half untouched.

## The direct map

`mm/direct_map.c` maps RAM only, as Linux: usable memory, the loader's reclaimable memory, the kernel and its modules. Not ACPI's tables, the framebuffer or other device memory: a hole may be device memory, and one page under two memory types is undefined. ACPI's tables get their own mappings, read-only, through `ioMap` (`acpi.md`). Tests: `tests/direct_map_test.c`.

- **Joined:** touching RAM regions of different types are joined first, so a 1 GiB page may span them; each run is cut inward to whole pages.
- **Bits:** writable, global, never executable.
- **Pages:** up to 1 GiB when the CPU has them (`cpuHas(CPU_1G_PAGES)`, CPUID 0x80000001 EDX bit 26, in `arch/cpu.h`), else 2 MiB. QEMU's default CPU has no 1 GiB pages, so `boot-test` runs the 2 MiB path and `boot-cpu-max-test` the 1 GiB one; Zen 4 has them.
- **Limit:** RAM past 64 TiB is refused (`-ERANGE`).

## The kernel's image

`mm/kernel_image.c` maps the kernel into its own tables, each kind of section with its own rights, as Linux's `mark_rodata_ro`: code read and execute, read-only data read, data and `.bss` read and write, all global, never writable and executable at once. The bounds come from the linker script (`arch/sections.h`), page-aligned; the physical address is the loader's base plus the offset, as Limine places the image in one piece. Pages up to 2 MiB where both addresses allow. Tests: `tests/kernel_image_test.c` (walked page by page: no page writable and executable).

- **Read-only after init,** Linux's `__ro_after_init`: data marked `RO_AFTER_INIT` (`arch/sections.h`) goes to `.data..ro_after_init`, which the linker script puts first in the data, pages of its own up to `kernelRoAfterInitEnd`. It is mapped writable but apart from the rest of the data, so no huge page holds both; once the boot has written it, `memoryProtectAfterInit` takes its write right away (`pageTableChange`), flushes the TLB, reads it back and logs `boot: read-only after init: 16 KiB write-protected`, as Linux's `mark_rodata_ro`. It holds the interrupt table (`interrupts.md`), a page of its own, the #MC's and user faults' handler pointers (`mce.md`, `syscalls.md`), the exception table, sorted at boot (`user-access.md`), the boot core's MTRRs (4.2 KiB, below) and the vector registers' choice (`fpu.md`).

- **The boot stack's guard:** one page of `.bss` is left unmapped, below the kernel's own 16 KiB boot stack (Linux's `THREAD_SIZE` on x86-64), so an overflow faults instead of writing over the data below.
- **Refused:** `-EINVAL` for bounds not page-aligned, out of order or below the base, or a guard not on a page of the data past the part read-only after init.

## Device memory

`mm/io_map.c` maps device memory into the vmalloc area with its flags, as Linux's `ioremap_prot`: the screen, ACPI's tables and devices' registers. The flags are a memory type and `PAGE_WRITE` where the kernel writes (the screen; registers, uncached through `memoryMapRegisters` in `init/memory.h`, as the xAPIC's page and the IOAPICs' windows; not firmware's tables, which are read-only and write-back); never executable, global; the whole pages around the range, the address returned pointing at the range itself. Tests: `tests/io_map_test.c`.

- **Memory types:** Linux's PAT layout (`PAT_LAYOUT` in `arch/paging.h`): 0 WB, 1 WC, 2 UC-, 3 UC, 4 WB, 5 WP, 6 UC-, 7 WT. The four the kernel uses are slots 0-3, picked by write-through and cache-disable alone (`PAGE_TYPE_*`), so the same bits work in 4 KiB and huge pages, whose PAT bits sit in different places. The register is loaded with the switch (below).
- **Placing:** a mapping of 2 MiB or more keeps its physical address's place within 2 MiB, so huge pages fit, as Linux aligns large ioremaps; a smaller one takes the lowest free page. An unmapped guard page follows each.
- **Addresses** from the vmalloc area's allocator once the slab is up; before it, from a cursor whose mappings the area then takes over (`vmalloc.md`).
- **Refused:** `-EINVAL` for a size of 0, a wrapping range or an unknown type; `-ENOMEM` when the area is used up or the cursor has made 8 mappings. A mapping failing part way is undone.
- **`ioUnmap`** takes a mapping back, Linux's `iounmap`: unmapped, then its range waits for the vmalloc area's purge, which flushes every core before freeing it; anything ioMap did not hand out panics (`vmalloc.md`).

## The switch

`kernelMain` then moves to the kernel's own boot stack (`cpuSwitchStack`): it lies in the kernel's `.bss`, at the same address in the loader's tables and ours, while the loader's stack lies in the loader's direct map, which our tables need not hold at the same place. There `kernelMainOnOwnStack` calls `memorySwitch`, which in order:

- **Panics without no-execute or PAT,** as every entry of the tables uses the no-execute bit, reserved and faulting without it; then turns on EFER's no-execute bit.
- **Reads the MTRRs** (below), then **loads Linux's PAT** (`cpuLoadPat`), Linux's `cache_bp_init` order. The PAT as FreeBSD's `pmap_init_pat`: caching off, caches and TLB emptied, the register written, emptied again, caching back on.
- **Loads the tables** (CR3), then CR0's write protection (the kernel too obeys read-only pages), then CR4's global pages, SMEP, SMAP and UMIP where the CPU has them (`cpuHas`). No page-table isolation: AMD is not affected by Meltdown.
- **Points the hand-over into the new tables:** the framebuffer's address and the direct map's offset.

After CR3 it draws and logs nothing (the MTRRs' lines come before it): the screen's old address lies in the loader's direct map, unmapped now, until `kernelMainOnOwnStack` moves the screen console (`consoleMoveScreen`) by the distance between the two addresses. Then `memoryLogSwitch` logs `boot: page tables: switched; no-execute, write protection, global pages on` (QEMU's default CPU; `..., SMEP, SMAP, UMIP on` with `--cpu max`). A planted skip of the console's move faults at the next line drawn: QEMU resets and closes, which the boot test reports.

## The MTRRs

Each core's memory types by physical range, under the PAT's (`mm/mtrr.h`, pure over `MtrrOps`; the research: `docs/research/MTRR.md`). Firmware sets them on every core; the kernel reads the boot core's and copies them onto each other core, as Linux's MTRR code (arch/x86/kernel/cpu/mtrr). Tests: `tests/mtrr_test.c`, on fake MSRs.

- **Read** (`mtrrRead`, Linux's `mtrr_bp_init`), from `memorySwitch` before the PAT: MTRRcap's pair count and fixed ranges, each pair, the 11 fixed MSRs, the default type with its E and FE, AMD's TOP_MEM2 when SYSCFG forces memory above 4 GiB to write-back. Without the feature, `MTRRs disabled (not available)`; with E clear, `MTRRs disabled by BIOS`, and no core is touched. Read-only after init.
- **`mtrr=debug`** prints them as Linux's `print_mtrr_state`: in QEMU, `MTRR default type: write-back`, the fixed ranges merged by type (`  00000-9FFFF write-back`, `  A0000-FFFFF uncachable`), each pair (`  0 base 0000080000000 mask 000FF80000000 uncachable`, `  2 disabled`). Any other value is refused, as Linux's.
- **Copied on each core as it arrives** (`mtrrKernelSyncThisCore`, from `coreArrive` in `smp/wake.c`), once its GS is set (the log's lock needs it) and before it writes anything the cores share. Linux's `cache_disable`: CR0's CD on and NW off, `wbinvd` (not with CPUID's self-snoop), CR4's PGE off, the TLB flushed, the default type written with its type, E and FE clear, `wbinvd` again. Then each pair, the fixed ranges and the default type compared with the boot core's and written only where they differ, a base's bits 8-11, a mask's 0-10 and the bits above the physical width ignored. Then `cache_enable`: the TLB flushed, the default type back, CD off, CR4 back.
- **Alone, not at once:** Linux copies on every core in one `stop_machine` after all are up; a core onlined later copies alone while the others wait. The others are not changing theirs, so each copies alone as it arrives, with no rendezvous and earlier than Linux's boot. Linux's lock over its saved CR4 and default type is not needed: they are the core's locals.
- **AMD's `MtrrFixDramModEn`** (SYSCFG bit 19, AMD from family 0xf), left set by firmware, is cleared before the fixed ranges are read or copied: `[Firmware Warn]: MTRR: CPU 2: SYSCFG[MtrrFixDramModEn] not cleared by BIOS, clearing this bit`.
- **Warned of** once every core is up (`mtrrKernelWarn`, Linux's `mtrr_state_warn`): `mtrr: your CPUs had inconsistent fixed MTRR settings`, `variable` and `MTRRdefType` for each kind any core changed, then `mtrr: probably your BIOS does not setup all CPUs.` and `mtrr: corrected configuration.`
- **In QEMU** all three warnings show on every boot with more than one core: its INIT zeroes a core's MTRRs (`x86_cpu_reset_hold`), where Intel's manual says INIT keeps them, so each woken core arrives with them off. `test-mtrr-check` copies a second time on each core, which finds nothing: `mtrr: test-mtrr-check: CPU#2 matches the boot core's`.
- **Not yet:** Linux's `MTRR map` lines and its type lookup, which page mappings use to avoid a type the MTRRs contradict; Linux's `MTRR: CPU 2: Writing MSR ... failed` and its safe SYSCFG read, until faulting MSR reads (`rdmsr_safe`, phase 4).
