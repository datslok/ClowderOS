# The vmalloc area

Covers: `src/mm/vmalloc_area.c`, `src/mm/vmalloc_area.h`

The vmalloc area is 32 TiB of kernel addresses at `ffffc00000000000` (`memory.md`) for mappings outside the direct map: device memory now, buffers of scattered pages and kernel stacks later. This part hands its addresses out and takes them back, as Linux's vmap areas; it maps nothing itself. Why this design and not vmem's lists: `docs/research/VMALLOC.md`. Tests: `tests/vmalloc_area_test.c`.

## Two trees

- **Free ranges** sit in a red-black tree by address (`rbtree.md`), each node keeping the largest free range in its subtree (`largestBelow`), Linux's `subtree_max_size`. Free ranges never touch: a range coming back is merged with its neighbours.
- **Ranges handed out** sit in a second tree by address, so a free is checked to be the start of one; anything else goes to `badFree`, which panics in the kernel.
- **One record a range** (`struct VmallocRange`, 40 bytes), from the setup's allocator: `kmalloc` in the kernel. A range wholly used moves its record from one tree to the other; shrinking one changes it in place; a split in the middle takes a second record. Every record is had before anything changes, so running out leaves the area as it was.

## Finding a range

- **The lowest fit,** Linux's `find_vmap_lowest_match`: one walk down, left while the left subtree holds a range sure to fit, else this range if it fits, else right. O(log n).
- **Alignment and phase:** an address at `phase` modulo `align`, both page multiples. `io_map.c` uses it to keep a large device mapping's place within 2 MiB, so huge pages fit.
- **Sure to fit** means `size + align - a page`: Linux pads by `align - 1`, but every start here is a page multiple. A lower range that fits only by where it starts may be passed over, as Linux's.
- **A guard page** after every range, always, as Linux's (its `VM_NO_GUARD` is marked dangerous): running off the end faults. Sizes are rounded up to pages, and a release returns the size without the guard.

## Before the slab

The boot maps the screen before `kmalloc` exists, so `io_map.c` places its first mappings with a cursor that only moves up, recording each (at most `IO_MAP_EARLY_MOST`, 8). `ioMapUseArea` hands them to the area with `vmallocAreaTake`, Linux's `vm_area_register_early`; from then on every device mapping comes from the area.

- **At boot** (`init/memory.c`), right after the slab: `boot: vmalloc area: 32 TiB, 1 mapping of the boot's taken over, 4004 KiB in use` in QEMU (the screen's 4000 KiB and its guard), checked first with a 2 MiB range, aligned, reserved and released.
- **A mapping that fails part way** keeps its range: the pages mapped before the error stay mapped until unmapping exists (`ROADMAP.md`, stage 8).

## Refused

- `-EINVAL`: an area not page-aligned, empty or wrapping; a size of 0; an alignment not a power of two of at least a page; a phase not a page multiple or not below the alignment; a take outside the area or not page-aligned.
- `-ENOMEM`: no room, or no record. `-EBUSY`: a take over anything not free.

## Cost

O(log n) a request, a take and a release, n the ranges; one record a range; nothing runs when idle. One core until phase 3, so no lock yet.
