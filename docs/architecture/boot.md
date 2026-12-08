# The boot hand-over

Covers: `src/boot/`, `src/lib/errno.h`, `src/arch/page.h`

What the kernel gets from Limine. The boot tests, which boot the kernel in QEMU and end with a pass code: `docs/architecture/boot-tests.md`. What is checked in the hand-over, and why: `docs/research/BOOT.md`.

## The hand-over

`src/boot/boot.h` is the kernel's whole view of its boot loader, so the loader can be swapped (CLAUDE.md, Decisions). `bootReadHandOver(info)` copies the hand-over into a `struct BootInfo` at once: Limine's answers live in bootloader-reclaimable memory, which the kernel reuses later. `kernelMain` keeps it static, as it is about 94 KB, mostly the symbols' room, and Limine promises only a 64 KB stack.

| Field | Holds |
|---|---|
| `memoryRegions`, `memoryRegionCount` | The memory map, at most `BOOT_MAX_MEMORY_REGIONS` (512) entries, each a base, a length and our own type |
| `directMapOffset` | Where all physical memory is mapped: physical `p` is at `directMapOffset + p` |
| `kernelPhysicalBase`, `kernelVirtualBase` | Where the kernel's image is, in physical and virtual memory |
| `framebuffer`, `hasFramebuffer` | The first screen: its address (a direct-map address), size, pitch (bytes a row) and colour layout (`pixels`: `BOOT_PIXELS_RGB` for Limine's RGB, else `BOOT_PIXELS_OTHER`), and `rotation`, the clockwise turn a panel mounted turned needs (Limine's `upright_rotation`, read only from response revision 2, where it exists; a value the protocol does not name is taken as none, so the picture shows, perhaps turned); none, or one the checks refuse, is no error |
| `rsdpPhysical` | ACPI's RSDP (Limine's RSDP feature), as a physical address: from base revision 4 Limine gives it in its own direct map, and ours holds no ACPI tables (`docs/architecture/acpi.md`); 0 when there is none, or for an address below the direct map, which this revision never gives |
| `commandLine` | The `cmdline:` of its `limine.conf` entry, at most `COMMAND_LINE_SIZE` (2048, Linux's name and size on x86, in `src/lib/command_line.h`) with its end byte, a longer one cut there (`commandLineCut`); empty when there is none |
| `symbols`, `symbolsRefusal` | The kernel's own functions and data, read from its ELF file (Limine's Executable File feature) as untrusted input and copied out of it, into room for `BOOT_MAX_SYMBOLS` (2,048) symbols and `BOOT_SYMBOL_NAMES_SIZE` (32 KiB) of names (`docs/architecture/symbols.md`); no file, or one that is not readable, is no error: `symbolsRefusal` says why, and call stacks keep raw addresses |
| `modules`, `moduleCount`, `moduleRefusal` | The files `limine.conf`'s `module_path:` lines name (Limine's Module feature), at most `BOOT_MAX_MODULES` (32): each a physical address, a size and its `module_string:` as `name`, cut to 63 bytes; `bootModuleFind(info, name)` finds one. Copied after the checks, as each must lie inside one kernel-and-modules region (`bootInKernelRegion`), memory never handed out; one outside, below Limine's direct map, or past the roof is dropped, not a stop, as Linux drops an initrd overlapping memory in use, and `moduleRefusal` says why |
| `refusal`, `screenRefusal` | Why, in plain words for the log: the hand-over was refused, or the screen dropped ("memory map not sorted", "rows narrower than the picture", "the loader gave none"); `nullptr` otherwise, cleared at each copy |

It returns 0, or a negative Linux error code (`src/lib/errno.h`, Linux's numbers) when the kernel cannot run on the hand-over, with `refusal` saying which check failed, since a code alone is too coarse (`-EFAULT` covers five). `kernelMain` then panics: `Kernel panic - not syncing: hand-over refused: <refusal> (error <code>)`; a dropped screen is logged as a warning with its reason. Each check records its reason through `bootRefuse(info, error, reason)` (`src/boot/check.h`), so a failing check is one line:

| Code | When |
|---|---|
| `-EOPNOTSUPP` | Limine does not comply with the base revision asked for |
| `-ENODATA` | No memory map, direct map offset or kernel address: Limine leaves a response null when it cannot answer |
| `-E2BIG` | More than 512 memory map entries |
| `-EINVAL`, `-ENOMEM`, `-EFAULT` | The checks below fail |

Limine's memory types map one to one onto ours (`BootMemoryType`); a type Limine adds later becomes reserved, as Linux, FreeBSD and Managarm treat unknown types.

**Two files:** `src/boot/limine.c` holds the requests a real Limine answers and gathers the responses into a `struct LimineAnswers` (`src/boot/limine_copy.h`); `src/boot/limine_copy.c` copies them into `BootInfo`. The copy is built into the Windows test program too, where `tests/boot_copy_test.c` feeds it made-up answers. Only `src/boot/` and that test include Limine's header (the docs check enforces it for `src/`, `docs/architecture/docs-check.md`).

## The checks

The copy ends by calling `bootCheck(info)` (`src/boot/check.h`), so no caller gets an unchecked hand-over. It runs four checks, each its own function, the memory map's first, and returns the first error; the last, the screen's, never refuses (a bad screen is dropped, not a stop). It checks Limine's promises on our own types, so the checks hold for any loader; a broken promise is a loader bug, cheap to find at boot (`docs/research/BOOT.md`). Tested in `tests/boot_check_test.c`.

| Memory map | On failure |
|---|---|
| Empty entries dropped first, as Linux and FreeBSD skip them | |
| Sorted by base; entries may share one | `-EINVAL` |
| No `base + length` past the top of the address space, as Linux | `-EINVAL` |
| Usable and loader-reclaimable entries whole pages (`PAGE_SIZE`, 4096, `src/arch/page.h`, with `pageUp` and `pageDown`, Linux's `PAGE_ALIGN` and `PAGE_ALIGN_DOWN`) and overlapping no other entry; other types may overlap each other | `-EINVAL` |
| Some usable memory | `-ENOMEM` |

One pass: in a sorted map an entry overlaps an earlier one exactly when it starts before the furthest end so far; usable entries never overlap each other, so the last one's end is theirs.

| Addresses | On failure |
|---|---|
| Limine's kernel address where the kernel's code runs (`kernelCodeStart`, in `limineCopy`): the kernel maps itself from it | `-EFAULT` |
| The kernel slid (KASLR) within the top 2 GiB, from its link address `KERNEL_VIRTUAL_BASE` up, by whole pages; `kernelSlide` the difference, and its symbols moved by it (`symbolsSlide`) | `-EFAULT` |
| Its physical base on a page and inside a kernel region (`BOOT_MEMORY_KERNEL_AND_MODULES`): anywhere else its pages could be handed out as free memory | `-EFAULT` |
| The direct map's offset in the top half (`TOP_HALF_START`, `0xffff800000000000` with 4-level paging, `src/arch/page.h`) and on a page | `-EFAULT` |

| Screen (`bootCheckFramebuffer`) | On failure |
|---|---|
| RGB at 32 bits a pixel, a non-null address, a width and a height | `hasFramebuffer` cleared: the kernel runs on without a screen, as Managarm does |
| Each colour 1 to 8 bits, inside the pixel: the console builds pixels from them | Cleared |
| Rows at least `width * 4` bytes; the size `pitch * height`, not `width * height * 4` (Asterinas's slip with padded rows), and its end, each checked before it is computed, so nothing wraps | Cleared |
| The address and the pitch multiples of 4, so every pixel is a whole, aligned 32-bit word (UEFI's always are: a page-aligned base, pitch = pixels a line × 4) | Cleared |

**Requests:** the kernel leaves structures in its image that Limine finds and answers before jumping in (`external/limine-protocol/PROTOCOL.md`). They sit in the sections `.limine_requests`, between a start marker (`.limine_requests_start`) and an end marker (`.limine_requests_end`); `src/arch/kernel.ld` keeps all three (`KEEP`), as nothing in the kernel refers to them and `--gc-sections` would drop them. Each is `volatile`, since Limine writes the responses behind the compiler's back.

**Base revision 6**, the newest; 0 to 5 are deprecated. Limine 12 refuses a revision it does not know, and sets the tag's last value to 0 when it complies.

## The command line

The hand-over keeps the line Limine gives, up to 2047 bytes (Linux's `COMMAND_LINE_SIZE` on x86, 2048 with the end byte). A longer line is cut there, as Linux's `setup_arch` cuts it; Linux says nothing, the kernel warns (`command line cut at 2047 bytes`). How it is read and applied: `docs/architecture/settings.md`. The boot tests' switches (`test-exit`) are settings, `TEST_SETTINGS` in `src/init/main.c` (`docs/architecture/boot-tests.md`).

## Cost

At boot, one scan of the command line; nothing after.
