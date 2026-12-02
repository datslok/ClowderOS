#include "lib/sort.h"

static void swapBytes(unsigned char *left, unsigned char *right, size_t size) {
    for (size_t index = 0; index < size; index++) {
        unsigned char kept = left[index];
        left[index] = right[index];
        right[index] = kept;
    }
}

// Moves the element at root down the heap of count elements until neither child is larger.
static void siftDown(unsigned char *base, size_t root, size_t count, size_t size,
                     int (*compare)(const void *, const void *)) {
    while (2 * root + 1 < count) {
        size_t child = 2 * root + 1;
        if (child + 1 < count && compare(base + child * size, base + (child + 1) * size) < 0) {
            child++;
        }
        if (compare(base + root * size, base + child * size) >= 0) {
            return;
        }
        swapBytes(base + root * size, base + child * size, size);
        root = child;
    }
}

void sort(void *base, size_t count, size_t size, int (*compare)(const void *left, const void *right)) {
    unsigned char *bytes = base;
    for (size_t root = count / 2; root > 0; root--) {
        siftDown(bytes, root - 1, count, size, compare);
    }
    for (size_t end = count; end > 1; end--) {
        swapBytes(bytes, bytes + (end - 1) * size, size);
        siftDown(bytes, 0, end - 1, size, compare);
    }
}
