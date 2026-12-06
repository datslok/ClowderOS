# Address spaces

Covers: `src/mm/address_space.c`, `src/mm/address_space.h`

The page tables a process's code runs in, the faults that fill them, and how a core moves between them at a switch. Why each choice: `docs/research/USER_MODE.md`. The tables themselves: `paging.md`; the switch between threads: `sched.md`.

## A space

`struct AddressSpace` is the page-table part of Linux's `mm_struct`: a top-level table (`root`, what CR3 takes) and a reference count, Linux's `mm_count`. Tests: `tests/address_space_test.c`, on fake physical pages (`tests/address_space_helpers.h`, shared with the loader's tests).

- **The kernel half is shared:** `addressSpaceCreate` makes a root and copies the kernel's 256 upper top-level entries into it (`pageTableCopyKernelHalf`, Linux's `pgd_ctor`). Those entries never change after boot, as the vmalloc area's are made at boot (`pageTablePrepareTop`, Linux's `preallocate_vmalloc_pages`) and every other kernel region is built whole then, so a copy never goes stale and nothing has to sync it.
- **User memory:** `addressSpaceMapZeroed` maps zeroed 4 KiB pages below `USER_SPACE_END` (Linux's `TASK_SIZE_MAX`, `arch/paging.h`) with the user bit and the rights asked, writing and no-execute only. Every table on the way carries the user bit too, as the CPU wants at each level (`paging.md`).
- **Bytes in:** `addressSpaceCopyIn(space, virtual, bytes, size)` writes through the kernel's own view of the pages (`pages->reach`), a page-table walk a page, so a page user code may only read or run is filled without ever being writable to it. `-EFAULT` past `USER_SPACE_END` or on a page that is not a mapped user page; the kernel's half, which every space shares, never takes a byte.
- **Regions:** the ranges that are the program's memory, Linux's VMAs (`struct Region`: start, end, flags with Linux's `VM_READ`, `VM_WRITE`, `VM_EXEC` and `VM_GROWSDOWN` values), in a red-black tree by address (`docs/architecture/rbtree.md`); why not Linux's maple tree yet: `docs/research/FAULTS.md`. `addressSpaceAddRegion` maps nothing and refuses an overlap with `-EEXIST`, as `MAP_FIXED_NOREPLACE`; `addressSpaceFindRegion` is `find_vma`, the region holding an address or else the lowest above it. Both O(log n), n the regions; a record each (`kmalloc`), freed children first at the last put.
- **Linux's `mm_struct` fields for programs:** `mmapBase`, `startBrk` and `brk`, set by the loader (`docs/architecture/exec.md`) for `brk` and `mmap`.
- **Freed at the last reference:** the regions, every page and table of the user half (`pageTableFreeUserHalf`), the root, the struct. Only 4 KiB pages are mapped yet, each one page from the pages' memory, but the zero page, which every space shares and none frees.
- **Where memory comes from:** a `struct AddressSpaceMemory`: tables, the kernel's root, zeroed user pages (the kernel's `KernelMemory.userPages`, from the buddy, not counted as tables), the struct (`kzalloc`), region records (`kmalloc`), and the refcount warning, logged once a boot as the scheduler's; the zero page (one buddy page taken at boot), this core's flush of one page (`invlpg`), and the two settings below. `memorySpacesAlive` counts the structs alive, for the boot's test.

## The fault

`addressSpaceFault(space, address, errorCode)` is Linux v6.12's `do_user_addr_fault` after its oops checks, for anonymous memory (`docs/research/FAULTS.md`). It answers with Linux's `SIGSEGV` codes: `FAULT_MAP_ERROR` (`SEGV_MAPERR`), `FAULT_ACCESS_ERROR` (`SEGV_ACCERR`), or `FAULT_OUT_OF_MEMORY` (`VM_FAULT_OOM`). Tests: `tests/address_space_fault_test.c`.

- **The region:** `find_vma`'s answer. None, or one above the address that does not grow down: `SEGV_MAPERR`.
- **The stack grows** (`expand_downwards`, `acct_stack_growth`) when the region above grows down: its start moves to the fault's page, however far below the stack pointer, as Linux v6.12 (its `do_user_addr_fault` never looks at RSP). Refused, as `SEGV_MAPERR`, below `mmap_min_addr`; within `stack_guard_gap` of an accessible region below that does not grow down (a `PROT_NONE` region or another stack keeps no gap); or past the space's `stackLimit` (RLIMIT_STACK at exec, 8 MiB; Linux reads the process's limit at each fault, which comes with `setrlimit`). Only the start moves and no region lies between, so the tree's order holds.
- **The rights** (`access_error`): a protection key's refusal; a write where the region forbids it; a read of a present page (a fetch from a page without execute rights); any access to a `PROT_NONE` region. As Linux, `VM_EXEC` is not checked: a fetch from a region without it maps the page without execute rights, and the fetch then faults on it, present, and is refused.
- **The page:** a read maps the zero page read-only (`do_anonymous_page`); a write maps a new zeroed page with the region's rights. A write to the zero page swaps in a zeroed page, no copy (`wp_page_copy`), flushes the old entry on this core and raises the space's `tlbGeneration`. A fault where the page is already as the access needs was a stale TLB entry, and is done.
- **Settings:** `stack_guard_gap=` in pages (1 MiB) and `sysctl.vm.mmap_min_addr=` (64 KiB, what Debian, Fedora and Ubuntu set; Linux's own default is 4 KiB) (`docs/architecture/settings.md`).
- **Who calls it:** the page fault hook (`irq/exceptions.h`'s `exceptionsSetPageFault`, set to `syscallPageFault`) for a fault at a user address from user mode, or from kernel mode once the reserved-bit and SMAP checks pass (a copy from user memory), before the user fault's signal and the exception table. Not in an interrupt handler or a kernel thread. A user thread out of memory dies by `SIGKILL`, standing in for Linux's OOM killer; a copy goes on to its fixup. Interrupts stay off until `mmap_lock` (`ROADMAP.md`).

**Cost:** a fault is one lookup (O(log n), n the regions), at most one page and the tables above it; the zero page's swap adds one `invlpg`. Memory never touched costs nothing.

## The switch

A thread names its space (`threadSetSpace`, holding a reference until it exits, as Linux's `exit_mm`); a kernel thread names none. Tests: `tests/space_switch_test.c`, real threads on a fake core counting CR3 loads.

- **Loaded only when it changes:** each core's queue keeps the space it has loaded (Linux's `cpu_tlbstate.loaded_mm`) and a reference to it. A switch onto a thread of another space loads that one (`loadSpace`, a CR3 write: every non-global TLB entry flushed, as there is no PCID yet) and takes a reference; two threads of one space switch with no load.
- **Kernel threads borrow:** a kernel thread runs on whatever the core has loaded (Linux's `enter_lazy_tlb`), so switching to one, or to the idle thread, costs no CR3 write.
- **A kept space flushed when it changed** (Linux's `tlb_gen`): the core notes the space's `tlbGeneration` at each load. Switching back to the space it kept, it loads it again if the generation moved, as a fault on another core may have replaced an entry this core's TLB still holds (the zero page, read-only). Threads sharing a space on several cores at once will need the change sent to the cores running it; that comes with `clone` (`ROADMAP.md`).
- **Let go after the switch:** the space a load replaced is let go by the next thread once the queue's lock is (Linux's `rq->prev_mm` and `mmdrop_lazy_tlb`), and a dead thread's space with its stack, so a last put never frees under the lock. A space is freed once no thread uses it and no core has it loaded.
- **A space outlives its last thread** while a core keeps it loaded, until that core loads another: at most one a core. Linux frees the pages at the last user (`mm_users`) and keeps only the struct and root for the lazy cores (`mm_count`); that split comes with `exit_group` and `munmap`, which also need the cores a space is loaded on for their TLB flushes.

**Cost:** a CR3 write when a core moves between user spaces, nothing between threads of one space or to kernel threads; two atomic counts a load. Nothing when no user space exists.

**At boot:** `boot-threads-test` runs `test-spaces` on 2 CPUs: a thread in each of two spaces reads CR3 on CPU 1, a kernel thread after each reads the borrowed one, and only the second space is left alive, held by CPU 1.
