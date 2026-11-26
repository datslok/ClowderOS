// The four functions C compilers call on their own, even for freestanding code: GCC "requires the freestanding
// environment provide memcpy, memmove, memset and memcmp", and Clang calls memset to clear a large struct
// (docs/research/MEMORY.md). The C standard's names and meanings, so the compiler's calls land here; the tests
// rename them (the Makefile's MEMORY_RENAMES).
#pragma once

#include <stddef.h>

void *memset(void *destination, int value, size_t size);
void *memcpy(void *restrict destination, const void *restrict source, size_t size);
// As memcpy, but the two may overlap.
void *memmove(void *destination, const void *source, size_t size);
// Below, at or above zero as the first differing byte, read as unsigned char, is below, equal to or above.
int memcmp(const void *left, const void *right, size_t size);
