# Checking the boot hand-over

What the kernel should check in what Limine hands it (the memory map, the direct map, the kernel's addresses, the framebuffer), from Limine's protocol and from how Linux, FreeBSD, Managarm, Asterinas and Haiku treat their loaders' hand-overs. Written Nov 25, 2026, before the code; the plan for phase 1's hand-over step.

Tags: **[read]** is stated in a source, **[inf]** is our inference, **[unverified]** was not read in the source itself.

## Sources

- Limine's protocol, vendored: `external/limine-protocol/PROTOCOL.md` (Memory Layout at Entry, Memory Map Feature, Framebuffer Feature, Executable Address Feature, Machine State at Entry).
- Linux: `arch/x86/kernel/e820.c` (`e820__update_table`, `e820__memblock_setup`), `arch/x86/include/asm/e820/types.h`, `arch/x86/kernel/setup.c` (`early_reserve_memory`, `trim_bios_range`, `setup_arch`), `drivers/firmware/sysfb_simplefb.c` (github.com/torvalds/linux).
- FreeBSD: `sys/amd64/amd64/machdep.c` (`add_physmap_entry`, `getmemsize`), `sys/vm/vm_param.h` (github.com/freebsd/freebsd-src).
- Managarm: `kernel/eir/boot/limine/entry.cpp`, `kernel/eir/generic/main.cpp`, `kernel/eir/generic/framebuffer.cpp` (github.com/managarm/managarm).
- Asterinas: `ostd/src/boot/memory_region.rs`, `ostd/src/arch/x86/boot/mod.rs` (github.com/asterinas/asterinas).
- Haiku: `src/system/boot/loader/kernel_args.cpp`, `src/system/boot/platform/efi/arch/x86_64/arch_mmu.cpp` (github.com/haiku/haiku).

## What Limine promises

| Promise | Source |
|---|---|
| Memory map entries are sorted by base address | [read] |
| Usable and bootloader-reclaimable entries are 4 KiB aligned and overlap no other entry; other types have neither guarantee | [read] |
| The kernel is mapped at or above `0xffffffff80000000`, physically contiguous, with one virtual-to-physical offset | [read] |
| The direct map's offset is the loader's choice and may change between boots; the kernel must ask for it | [read] |
| A feature the loader cannot answer leaves its response pointer untouched (null) | [read] |
| All responses, the loader's page tables and the entry stack (at least 64 KiB) live in bootloader-reclaimable memory | [read] |
| Framebuffers: zero, one or more; the only memory model defined is RGB; bits per pixel and pitch are not promised | [read] |

So the kernel copies what it needs out of loader memory before ever reusing it, checks every response for null, and checks the framebuffer's numbers before drawing [inf].

## How others treat their hand-over

| Kernel | Memory map | On a bad value | Framebuffer |
|---|---|---|---|
| Linux | Sorts change points; on overlap the highest type number (the least usable) wins; zero-size entries skipped; a `base + size` that wraps fails the table; neighbours of one type merged. At most 128 entries plus 3 per NUMA node. Only RAM goes to memblock, trimmed to whole pages [trim: unverified] | A bad firmware map falls back to a fake one from the BIOS sizes; a bad user map (`memmap=`) panics | `sysfb`: bits per pixel and masks must match a known format, no alpha; refuses address 0 and `height * stride > size`, though its product is 32-bit with no overflow check |
| FreeBSD | Zero length ignored; an overlapping region dropped; neighbours merged; at most 63 ranges, then "too many segments" and the rest ignored. Usable rounded in to pages | Panics only with no map at all; everything else dropped or clamped | Not researched |
| Managarm (Limine) | No checks: "Limine guarantees" it; unknown types treated as reserved; regions under 32 MiB discarded | Asserts the memory map response exists; does not check the direct map's or the kernel address's | Uses the first; draws only if 32 bits per pixel and `address + height * pitch` does not overflow, else boots on without it |
| Asterinas | Usable shrunk to pages, other types grown; on overlap the least usable type wins; at most 512 regions, then a panic | Panics on a missing map | Sizes it as `width * height * bpp / 8`, ignoring pitch: too small when rows are padded |
| Haiku | Rounded to pages, sorted, overlapping or touching ranges merged; at most 32; usable clamped to 1 MiB-512 GiB, then reserved subtracted | A full table returns an error | Not researched |

Low memory: Linux reserves the first 64 KiB ("some BIOSes corrupt low memory") and in the end the whole first 1 MiB; FreeBSD skips the first 64 KiB on real hardware; Haiku starts at 1 MiB [read]. That is the physical allocator's choice, phase 2's.

## The plan

The kernel copies the hand-over into its own types behind `src/boot/boot.h` at once, then checks it. The checks work on our types, not Limine's, so they run on Windows against made-up hand-overs; the boot test shows a real one passes.

| Check | Why | On failure |
|---|---|---|
| The base revision and every response present (memory map, direct map, kernel address) | Null when the loader cannot answer [read]; Managarm skips two of these | Stop |
| Memory map: at most 512 entries, sorted, no `base + length` wrapping, usable and reclaimable entries page-aligned and overlapping nothing, some usable memory | Limine's promises, checked: a broken one is a loader bug, cheap to find at boot [inf]. 512 as Asterinas; about 12 KB | Stop |
| Memory map: zero-length entries dropped, unknown types kept as reserved | As Linux, FreeBSD and Managarm | Carry on |
| The kernel at its link address `0xffffffff80000000` (it is not relocatable), its physical base page-aligned and inside the executable's map entry | The linker script assumes it [inf] | Stop |
| The direct map's offset in the top half, page-aligned | Pointers in responses are direct-map addresses [read] | Stop |
| The framebuffer: the first one, RGB, 32 bits per pixel, a non-null address, `pitch >= width * 4`, `pitch * height` without overflow | Managarm's and Linux's checks, sized by pitch, unlike Asterinas | Carry on without a screen |

"Stop" halts: the boot test then fails, and serial logging (the next step) adds the reason.

Cost: one pass over the map at boot, its 100-200 entries on a UEFI PC [inf]; nothing after.
