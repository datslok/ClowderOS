// Linux's sort (lib/sort.c): a heapsort, so no recursion, no memory taken and at most n log n compares whatever the
// order; not stable, as Linux's.
#pragma once

#include <stddef.h>

// Sorts count elements of size bytes at base into the order compare gives (negative, 0, positive, as qsort's).
void sort(void *base, size_t count, size_t size, int (*compare)(const void *left, const void *right));
