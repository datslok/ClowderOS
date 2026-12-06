# Address spaces

Covers: `src/mm/address_space.c`, `src/mm/address_space.h`

The page tables a process's code runs in, and how a core moves between them at a switch. Why each choice: `docs/research/USER_MODE.md`. The tables themselves: `paging.md`; the switch between threads: `sched.md`.

## A space

`struct AddressSpace` is the page-table part of Linux's `mm_struct`: a top-level table (`root`, what CR3 takes) and a reference count, Linux's `mm_count`. Tests: `tests/address_space_test.c`, on fake physical pages (`tests/address_space_helpers.h`, shared with the loader's tests).

- **The kernel half is shared:** `addressSpaceCreate` makes a root and copies the kernel's 256 upper top-level entries into it (`pageTableCopyKernelHalf`, Linux's `pgd_ctor`). Those entries never change after boot, as the vmalloc area's are made at boot (`pageTablePrepareTop`, Linux's `preallocate_vmalloc_pages`) and every other kernel region is built whole then, so a copy never goes stale and nothing has to sync it.
- **User memory:** `addressSpaceMapZeroed` maps zeroed 4 KiB pages below `USER_SPACE_END` (Linux's `TASK_SIZE_MAX`, `arch/paging.h`) with the user bit and the rights asked, writing and no-execute only. Every table on the way carries the user bit too, as the CPU wants at each level (`paging.md`).
- **Bytes in:** `addressSpaceCopyIn(space, virtual, bytes, size)` writes through the kernel's own view of the pages (`pages->reach`), a page-table walk a page, so a page user code may only read or run is filled without ever being writable to it. `-EFAULT` past `USER_SPACE_END` or on a page that is not a mapped user page; the kernel's half, which every space shares, never takes a byte.
- **Regions:** the ranges that are the program's memory, Linux's VMAs (`struct Region`: start, end, flags with Linux's `VM_READ`, `VM_WRITE`, `VM_EXEC` and `VM_GROWSDOWN` values), in a red-black tree by address (`docs/architecture/rbtree.md`); why not Linux's maple tree yet: `docs/research/FAULTS.md`. `addressSpaceAddRegion` maps nothing and refuses an overlap with `-EEXIST`, as `MAP_FIXED_NOREPLACE`; `addressSpaceFindRegion` is `find_vma`, the region holding an address or else the lowest above it. Both O(log n), n the regions; a record each (`kmalloc`), freed children first at the last put.
- **Linux's `mm_struct` fields for programs:** `mmapBase`, `startBrk` and `brk`, set by the loader (`docs/architecture/exec.md`) for `brk` and `mmap`.
- **Freed at the last reference:** the regions, every page and table of the user half (`pageTableFreeUserHalf`), the root, the struct. Only 4 KiB pages are mapped yet, each one page from the pages' memory.
- **Where memory comes from:** a `struct AddressSpaceMemory`: tables, the kernel's root, zeroed user pages (the kernel's `KernelMemory.userPages`, from the buddy, not counted as tables), the struct (`kzalloc`), region records (`kmalloc`), and the refcount warning, logged once a boot as the scheduler's. `memorySpacesAlive` counts the structs alive, for the boot's test.

## The switch

A thread names its space (`threadSetSpace`, holding a reference until it exits, as Linux's `exit_mm`); a kernel thread names none. Tests: `tests/space_switch_test.c`, real threads on a fake core counting CR3 loads.

- **Loaded only when it changes:** each core's queue keeps the space it has loaded (Linux's `cpu_tlbstate.loaded_mm`) and a reference to it. A switch onto a thread of another space loads that one (`loadSpace`, a CR3 write: every non-global TLB entry flushed, as there is no PCID yet) and takes a reference; two threads of one space switch with no load.
- **Kernel threads borrow:** a kernel thread runs on whatever the core has loaded (Linux's `enter_lazy_tlb`), so switching to one, or to the idle thread, costs no CR3 write.
- **Let go after the switch:** the space a load replaced is let go by the next thread once the queue's lock is (Linux's `rq->prev_mm` and `mmdrop_lazy_tlb`), and a dead thread's space with its stack, so a last put never frees under the lock. A space is freed once no thread uses it and no core has it loaded.
- **A space outlives its last thread** while a core keeps it loaded, until that core loads another: at most one a core. Linux frees the pages at the last user (`mm_users`) and keeps only the struct and root for the lazy cores (`mm_count`); that split comes with `exit_group` and `munmap`, which also need the cores a space is loaded on for their TLB flushes.

**Cost:** a CR3 write when a core moves between user spaces, nothing between threads of one space or to kernel threads; two atomic counts a load. Nothing when no user space exists.

**At boot:** `boot-threads-test` runs `test-spaces` on 2 CPUs: a thread in each of two spaces reads CR3 on CPU 1, a kernel thread after each reads the borrowed one, and only the second space is left alive, held by CPU 1.
