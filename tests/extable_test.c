// The exception table (lib/extable.h): sorted by instruction with each offset rewritten for its entry's new place, as
// Linux's sort_extable, and searched for a faulting instruction's fixup.
#include "lib/extable.h"
#include "test.h"

// Stand-ins for the kernel's code: instructions and fixups point into it. The tables are static too, within 2 GiB
// of it as the kernel image's are; a stack on Windows lies further off than an offset reaches.
static char code[256];

static void point(struct ExceptionTableEntry *entry, size_t instruction, size_t fixup) {
    entry->instruction = (int32_t)((intptr_t)&code[instruction] - (intptr_t)&entry->instruction);
    entry->fixup = (int32_t)((intptr_t)&code[fixup] - (intptr_t)&entry->fixup);
}

static uintptr_t at(size_t place) {
    return (uintptr_t)&code[place];
}

TEST(aSortedTableGivesEachInstructionsFixup) {
    static struct ExceptionTableEntry entries[3];
    point(&entries[0], 10, 100);
    point(&entries[1], 20, 110);
    point(&entries[2], 30, 120);
    CHECK_EQUAL(exceptionTableFixup(entries, 3, at(10)), at(100));
    CHECK_EQUAL(exceptionTableFixup(entries, 3, at(20)), at(110));
    CHECK_EQUAL(exceptionTableFixup(entries, 3, at(30)), at(120));
}

// Any other instruction is not one allowed to fault: 0, so the fault oopses.
TEST(anInstructionNotInTheTableHasNoFixup) {
    static struct ExceptionTableEntry entries[2];
    point(&entries[0], 10, 100);
    point(&entries[1], 20, 110);
    CHECK_EQUAL(exceptionTableFixup(entries, 2, at(9)), (uintptr_t)0);
    CHECK_EQUAL(exceptionTableFixup(entries, 2, at(11)), (uintptr_t)0);
    CHECK_EQUAL(exceptionTableFixup(entries, 2, at(21)), (uintptr_t)0);
    CHECK_EQUAL(exceptionTableFixup(entries, 0, at(10)), (uintptr_t)0);
}

// Entries the linker laid out by file, out of order: after the sort each still names its own fixup, though it moved.
TEST(sortingKeepsEachEntrysTargetsAsItMoves) {
    static struct ExceptionTableEntry entries[5];
    point(&entries[0], 50, 150);
    point(&entries[1], 10, 110);
    point(&entries[2], 40, 140);
    point(&entries[3], 20, 120);
    point(&entries[4], 30, 130);
    exceptionTableSort(entries, 5);
    for (size_t index = 0; index < 5; index++) {
        uintptr_t instruction =
            (uintptr_t)&entries[index].instruction + (uintptr_t)(intptr_t)entries[index].instruction;
        CHECK_EQUAL(instruction, at(10 * (index + 1)));
    }
    for (size_t place = 10; place <= 50; place += 10) {
        CHECK_EQUAL(exceptionTableFixup(entries, 5, at(place)), at(place + 100));
    }
}

TEST(sortingNoneOrOneEntryChangesNothing) {
    exceptionTableSort(nullptr, 0);
    static struct ExceptionTableEntry entry;
    point(&entry, 10, 100);
    exceptionTableSort(&entry, 1);
    CHECK_EQUAL(exceptionTableFixup(&entry, 1, at(10)), at(100));
}
