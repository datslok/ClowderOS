// Linux's exception table (arch/x86/mm/extable.c, lib/extable.c): each kernel instruction allowed to fault, a user
// copy's, and where the kernel goes on from instead of an oops. Entries hold 32-bit offsets from their own fields, as
// Linux's: half the size of addresses, and nothing for the loader to fix when it slides the kernel.
#pragma once

#include <stddef.h>
#include <stdint.h>

struct ExceptionTableEntry {
    int32_t instruction;
    int32_t fixup;
};

// Into the instructions' order, for exceptionTableFixup's binary search: the linker lays the entries out by object
// file, not by address. Each offset is rewritten for the place its entry moves to (Linux's sort_extable and swap_ex).
void exceptionTableSort(struct ExceptionTableEntry *entries, size_t count);

// Where the instruction at address goes on from, 0 when the table does not name it. Sorted entries; O(log count).
uintptr_t exceptionTableFixup(const struct ExceptionTableEntry *entries, size_t count, uintptr_t address);
