# KASLR: the kernel and its regions at random places

Where the kernel's image, the direct map, vmalloc and the page array go each boot, and who picks: from Linux, Limine and our own build. Written Dec 4, 2026, before the code; the plan for the roadmap's KASLR step. The layout it moves: `docs/research/MEMORY.md`, "Paging"; the random source: `docs/research/RANDOM.md`.

Tags: **[read]** is stated in a source, **[inf]** is our inference, **[unverified]** was recalled or summarised, not read in the source itself.

## Sources

- Linux (github.com/torvalds/linux, master 007722b8211f, read Dec 4, 2026): `arch/x86/mm/kaslr.c`, `arch/x86/Kconfig` (`RANDOMIZE_BASE`, `RANDOMIZE_MEMORY`, `RANDOMIZE_MEMORY_PHYSICAL_PADDING`), `arch/x86/kernel/setup.c` (`dump_kernel_offset`), `Documentation/admin-guide/kernel-parameters.txt` (`nokaslr`).
- Limine (github.com/limine-bootloader/limine, branch v12.x, read Dec 4, 2026; we ship 12.11.1): `common/lib/elf.c`, `common/lib/rand.s2.c`, `CONFIG.md`; `external/limine-protocol/PROTOCOL.md`.
- Our own build, measured: the kernel linked both ways (`llvm-size`, `llvm-readelf`).

## Why

- Every address was the same each boot: the kernel at `ffffffff80000000`, RAM at `ffff800000000000`, vmalloc and the page array fixed. A bug that writes to a chosen address then needs no leak to aim [inf].
- Managarm, Haiku and Asterinas use fixed addresses (`MEMORY.md`) [read].

## Linux: the kernel's image

- Its decompressor picks the slide before the kernel runs: "The virtual address will be randomized from 16MB up to 1GB (9 bits of entropy)"; "PHYSICAL_ALIGN must be at a minimum of 2MB" [read, Kconfig].
- The physical address separately, "anywhere between 16MB and the top of physical memory (up to 64TB)" [read].
- Entropy from RDRAND, RDTSC mixed in, else the i8254 timer [read].
- On panic: `Kernel Offset: 0x%lx from 0x%lx (relocation range: 0x%lx-0x%lx)`, or `Kernel Offset: disabled` [read, `dump_kernel_offset`]. `nokaslr` turns off the kernel's and modules' slide [read].

## Linux: the regions

- `kernel_randomize_memory` moves the direct map, vmalloc and vmemmap (the page array), "ordered based on virtual addresses. This order is kept after randomization" [read].
- The space: from `__PAGE_OFFSET_BASE_L4` (`ffff888000000000`) to `CPU_ENTRY_AREA_BASE` [read].
- Sizes: the direct map is RAM's top rounded up to TiB plus `RANDOMIZE_MEMORY_PHYSICAL_PADDING` (10 TiB with memory hotplug, else 0), capped at the full 64 TiB; vmalloc its fixed `VMALLOC_SIZE_TB`; vmemmap the direct map's pages times `sizeof(struct page)`, rounded up to TiB [read].
- The walk: the spare space (`remain_entropy`) is what the three leave; region i takes a random part of `remain / (regions left)`, masked to 1 GiB (`PUD_MASK`), adds it, then its size, then rounds up to the next 1 GiB; what it took leaves the pool [read].
- The random: one `kaslr_get_random_long("Memory")` seeds a `prandom` state, which draws each region's number [read]. "On average 30,000 different possible virtual addresses for each memory section" (about 15 bits) [read].
- `direct_map_physmem_end` records the top the direct map can reach once it is shrunk [read].
- The pool subtracts only the sizes, while each region adds a 1 GiB step after it (`round_up(vaddr + 1, PUD_SIZE)`), so with the highest draws the last region could end up to 2 GiB past `vaddr_end` [inf, from the code]. Ours counts the steps.

## Limine

- **Its slide:** for a relocatable executable with `kaslr: yes` ("KASLR is disabled by default"), `slide = (safe_rand32() & ~(max_align - 1))`, tried again until the image fits above `0xffffffff80000000` [read]. The step is the largest segment alignment, at least 4096 [read].
- **Its random:** `safe_rand32` takes RDSEED, else RDRAND, 64-bit reads; when both fail it falls back to PCG32 seeded otherwise, silently [read].
- **Physical:** the image's memory comes from `ext_mem_alloc_type_aligned`, not randomised [read].
- **Relocations:** it applies `DT_RELA` and `DT_RELR` tables found through `PT_DYNAMIC`; on x86-64 `R_X86_64_RELATIVE`, `_64`, `GLOB_DAT`, `JUMP_SLOT` [read]. The protocol: a position-independent executable may be relocated "as it sees fit, potentially performing slide randomisation" [read].
- Its own HHDM randomising (`randomise_hhdm_base`) does not matter to us: our page tables put the direct map where we choose [inf].

## Our build, measured

- Linked position-independent (`-fPIE -fdirect-access-external-data`, `-pie -z text -z pack-relative-relocs`), the default code model instead of `-mcmodel=kernel`: code 169,129 bytes against 168,537 (+0.35%); 338 stored addresses, as 160 bytes of RELR; no GOT [read, measured].
- Constant tables holding addresses go to `.data.rel.ro`: placed with read-only data, as nothing writes them after the loader [read, measured].
- The kernel's code is 165 KB, so no 2 MiB page covers it: Linux's 2 MiB step buys us nothing yet, and Limine's 4 KiB step gives about 19 bits (2 GiB / 4 KiB) [inf].
- Booted with `kaslr: yes`, the moved kernel ran until the check of its link address refused it [read, measured].

## The plan

- **The image (the user's choice, Dec 4, 2026):** Limine slides it, `kaslr: yes`; our own loader later does the same. The kernel accepts any page-aligned base in the top 2 GiB that is where it runs; symbols are moved by the slide; a panic prints Linux's `Kernel Offset` line.
- **Gap:** the physical address is not randomised; it goes on the roadmap's own-loader item, where Linux does it too.
- **The regions:** Linux's walk, in a pure function in `mm/` tested on Windows. The space from `ffff800000000000` to below the kernel's 2 GiB; the direct map sized to RAM's top rounded to TiB, no padding until there is hotplug; the page array its 64 bytes a page, rounded to TiB. The random from the kernel's generator, started before the page tables are built. Bases become variables, read-only after init, as Linux's `page_offset_base`.
- **Setting:** `nokaslr` keeps the regions at their fixed places; the image follows Limine's line, and the kernel warns when `nokaslr` meets a slid image.
- **Cost:** one load per physical-to-virtual translation instead of a constant (Linux's too); +0.35% code; nothing at idle [inf, measured].
