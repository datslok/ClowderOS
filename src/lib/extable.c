#include "lib/extable.h"

#include "lib/sort.h"

static uintptr_t instructionOf(const struct ExceptionTableEntry *entry) {
    return (uintptr_t)&entry->instruction + (uintptr_t)(intptr_t)entry->instruction;
}

// While sorting, each offset is from its entry's place in the table rather than from its own entry, so entries move
// as plain bytes through lib/sort's heapsort; made relative to their new places after. A field's own place within
// its entry is the same before and after, so it cancels.
static void offsetsFromStart(struct ExceptionTableEntry *entries, size_t count, int64_t sign) {
    for (size_t index = 0; index < count; index++) {
        int64_t place = (int64_t)(index * sizeof(entries[0]));
        entries[index].instruction = (int32_t)(entries[index].instruction + sign * place);
        entries[index].fixup = (int32_t)(entries[index].fixup + sign * place);
    }
}

static int compareInstructions(const void *left, const void *right) {
    int32_t a = ((const struct ExceptionTableEntry *)left)->instruction;
    int32_t b = ((const struct ExceptionTableEntry *)right)->instruction;
    return (a > b) - (a < b);
}

void exceptionTableSort(struct ExceptionTableEntry *entries, size_t count) {
    offsetsFromStart(entries, count, 1);
    sort(entries, count, sizeof(entries[0]), compareInstructions);
    offsetsFromStart(entries, count, -1);
}

uintptr_t exceptionTableFixup(const struct ExceptionTableEntry *entries, size_t count, uintptr_t address) {
    size_t low = 0;
    size_t high = count;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        uintptr_t instruction = instructionOf(&entries[middle]);
        if (instruction == address) {
            const struct ExceptionTableEntry *entry = &entries[middle];
            return (uintptr_t)&entry->fixup + (uintptr_t)(intptr_t)entry->fixup;
        }
        if (instruction < address) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    return 0;
}
