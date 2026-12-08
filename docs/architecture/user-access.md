# Copies from and to user memory

Covers: `src/arch/user_access.c`, `src/arch/user_access.h`, `src/arch/user_copy.S`, `src/lib/extable.c`, `src/lib/extable.h`

How the kernel reads and writes memory a program points it at, as Linux v6.12 does (its uaccess.h, generic and x86-64, and x86's extable.c). The pointer is untrusted input: it may name the kernel, an unmapped page, or a range running off user space's end. Tests: `tests/user_access_test.c`, `tests/extable_test.c`, `tests/exception_fixup_test.c`; in QEMU, `boot-user-test` and `boot-user-max-test` (with SMAP).

## The copy

`copyFromUser(to, from, size)`, Linux's `copy_from_user`, returns the bytes not copied, 0 when all were:

- **The range check,** `userAccessOk`, Linux's `__access_ok`: the range's end, one past its last byte, at most `USER_POINTER_MAX` (2^47 − 4096 − 1, Linux's `USER_PTR_MAX` with 4-level paging) and not wrapped past 2^64. A refused range copies nothing. Linux checks only the start for a small constant size and trusts the guard page past user space to fault; here every size gets the full check.
- **A speculation barrier,** LFENCE (Linux's `barrier_nospec`), so a mispredicted check cannot load kernel memory into the cache (Spectre v1). On x86-64, Linux v6.12 masks the pointer instead (`mask_user_address`: a kernel pointer becomes all ones and faults), which saves the fence but depends on the top of the address space faulting. Measure before switching to it.
- **`copyUserGeneric`** (`arch/user_copy.S`): one `rep movsb` between STAC and CLAC where SMAP is on (`STAC_IF_SMAP`, `CLAC_IF_SMAP`: patched in at boot, `code-patching.md`), so user pages are open to the kernel for that instruction alone. A fault stops it with RCX counting the bytes left; the fixup returns that count. Linux uses `rep_movs_alternative` on CPUs without FSRM; one `rep movsb` everywhere until a measurement says otherwise.
- **The rest zeroed,** as Linux's `_copy_from_user`: after a short copy, the destination's tail holds no stale kernel bytes for a caller to pass on.

`copyToUser(to, from, size)`, Linux's `copy_to_user`, is the same check, barrier and copy the other way. Linux v6.12 has no barrier there, but masks the pointer in `put_user`; ours keeps a mispredicted check from storing a program's bytes over kernel memory even speculatively (Spectre v1.1).

## The exception table

Each kernel instruction allowed to fault, with where to go on from (`EXCEPTION_TABLE instruction, fixup` in `arch/asm.h`, Linux's `_ASM_EXTABLE_UA`):

- **Entries** are two 32-bit offsets, each from its own field, as Linux's: half the size of addresses, and nothing for the loader to fix when it slides the kernel. The linker gathers the `__ex_table` sections into the data that becomes read-only after init (`exceptionTableStart`, `exceptionTableEnd`).
- **Sorted at boot,** in `kernelMain` just after the IDT, while that data is still writable (`exceptionTableSort`, Linux's `sort_extable`): the linker lays entries out by object file, not by address. Offsets are made relative to each entry's place in the table, sorted by `lib/sort`'s heapsort, then made relative to their new places.
- **Searched on a fault** (`exceptionsFixup` in `irq/exceptions.c`, Linux's `fixup_exception`): for a #PF or #GP in kernel mode, a binary search for RIP; if found, RIP moves to the fixup and the fault returns. It refuses Linux's two cases first:
  - a page fault with a reserved bit set (`pgtable_bad`);
  - a page fault on a user address with AC clear where SMAP is on: the kernel touched user memory without STAC, so it oopses.

**Cost:** a copy is the range check, a fence, two flag reads and `rep movsb`. The table costs one sort at boot (n log n, one entry today) and a binary search only when the kernel faults at a user address. Nothing while no program calls.

**A fault in a copy maps first:** a page fault at a user address that passes the two checks above goes to the page fault hook before the table is searched, as Linux's `do_user_addr_fault`: the stack's growth and pages on first touch (`docs/architecture/address-spaces.md`). Only a fault it refuses reaches the fixup.
