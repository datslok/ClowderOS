# Sorting

Covers: `src/lib/sort.c`, `src/lib/sort.h`

`sort(base, count, size, compare)`, Linux's `sort` from `lib/sort.c`: a heapsort over elements of any size, ordered by a compare function as C's `qsort` takes. First used to check the MADT's cores against the loader's (`docs/architecture/smp.md`).

- **Why a heapsort,** as Linux's: no recursion, so no stack that grows with the input; no memory taken; at most about 2n log n compares whatever the order, where a quicksort can fall to n². Not stable, as Linux's: equal elements may change places.
- **The heap:** built from the middle down, each parent sifted below its larger child; then the largest swapped to the end and the rest sifted again. Elements move byte by byte, any size; Linux's word-sized swaps are a speed-up to add when a sort shows in a measurement.
- **Cost:** O(n log n) compares and swaps, nothing at rest.
- **Tests** (`tests/sort_test.c`): words ascending, duplicates kept, none, one, sorted and reversed runs, elements wider than a word moved whole, and random runs of every length to 300 against ascending order and their sum and xor. Seen failing: the larger child picked as the smaller.
