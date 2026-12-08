#include "lib/symbols.h"
#include "test.h"

#include <string.h>

// The kernel's symbols, sorted by address, searched for the one holding an address (docs/research/LOGGING.md).

// A guard before the table's room, holding every address: a search reading before the first symbol finds it.
static struct {
    struct Symbol guard;
    struct Symbol entries[4];
} room;
static char names[32];
static struct SymbolTable table;

static void start(void) {
    room.guard = (struct Symbol){.address = 0, .size = UINT64_MAX, .name = 0, .kind = SYMBOL_DATA};
    symbolsInit(&table, room.entries, sizeof(room.entries) / sizeof(room.entries[0]), names, sizeof(names));
}

static void add(uint64_t address, uint64_t size, enum SymbolKind kind, const char *name) {
    symbolsAdd(&table, address, size, kind, name, strlen(name));
}

// The name of the symbol holding address, or "none".
static const char *nameAt(uint64_t address) {
    const struct Symbol *symbol = symbolsFind(&table, address);
    return symbol == nullptr ? "none" : symbolsName(&table, symbol);
}

// Added in any order, found by address: from a symbol's start to its last byte.
TEST(aSymbolHoldsItsBytes) {
    start();
    add(0x1040, 0x10, SYMBOL_FUNCTION, "b");
    add(0x1000, 0x20, SYMBOL_FUNCTION, "a");
    symbolsFinish(&table);
    CHECK_EQUAL(nameAt(0xfff), "none");
    CHECK_EQUAL(nameAt(0x1000), "a");
    CHECK_EQUAL(nameAt(0x101f), "a");
    CHECK_EQUAL(nameAt(0x1020), "none");
    CHECK_EQUAL(nameAt(0x1040), "b");
    CHECK_EQUAL(nameAt(0x104f), "b");
    CHECK_EQUAL(nameAt(0x1050), "none");
    CHECK_EQUAL(nameAt(UINT64_MAX), "none");
}

// A symbol without a size (st_size 0, as some assembly) reaches to the next one, as Linux sizes every symbol; the
// last one holds only its own address.
TEST(aSymbolWithoutASizeReachesTheNext) {
    start();
    add(0x1000, 0x20, SYMBOL_FUNCTION, "a");
    add(0x1020, 0, SYMBOL_FUNCTION, "c");
    add(0x1040, 0, SYMBOL_FUNCTION, "z");
    symbolsFinish(&table);
    CHECK_EQUAL(nameAt(0x1020), "c");
    CHECK_EQUAL(nameAt(0x103f), "c");
    CHECK_EQUAL(table.symbols[1].size, 0x20u);
    CHECK_EQUAL(nameAt(0x1040), "z");
    CHECK_EQUAL(nameAt(0x1041), "none");
}

// Data symbols are kept too, with their kind, for what reads the table later.
TEST(eachSymbolKeepsItsKind) {
    start();
    add(0x2000, 8, SYMBOL_DATA, "counter");
    add(0x1000, 8, SYMBOL_FUNCTION, "main");
    symbolsFinish(&table);
    const struct Symbol *counter = symbolsFind(&table, 0x2004);
    REQUIRE(counter != nullptr);
    CHECK_EQUAL(counter->kind, SYMBOL_DATA);
    CHECK_EQUAL(symbolsFind(&table, 0x1000)->kind, SYMBOL_FUNCTION);
}

// Past the room for symbols or for names, the symbols that fit are kept and the rest counted.
TEST(pastTheRoomSymbolsAreCounted) {
    start();
    for (uint64_t index = 0; index < 6; index++) {
        add(0x1000 + index * 0x10, 0x10, SYMBOL_FUNCTION, "f");
    }
    CHECK_EQUAL(table.count, 4u);
    CHECK_EQUAL(table.dropped, 2u);
    start();
    add(0x1000, 1, SYMBOL_FUNCTION, "a_name_that_fills_most_of_it");
    add(0x2000, 1, SYMBOL_FUNCTION, "another");
    CHECK_EQUAL(table.count, 1u);
    CHECK_EQUAL(table.dropped, 1u);
    symbolsFinish(&table);
    CHECK_EQUAL(nameAt(0x1000), "a_name_that_fills_most_of_it");
    start();
    add(0x1000, 1, SYMBOL_FUNCTION, "a_name_of_thirty_characters_xx");
    add(0x2000, 1, SYMBOL_FUNCTION, "b");
    CHECK_EQUAL(table.count, 1u);
    CHECK_EQUAL(table.dropped, 1u);
    start();
    add(0x1000, 1, SYMBOL_FUNCTION, "a_name_of_thirty_one_characters");
    CHECK_EQUAL(table.count, 1u);
}

// Code mapped a second time gets its name there; the symbol before it keeps its size.
TEST(aSymbolAddedLaterIsFoundAndChangesNoOther) {
    start();
    add(0x1000, 0x20, SYMBOL_FUNCTION, "a");
    add(0x2000, 0, SYMBOL_DATA, "last");
    symbolsFinish(&table);
    symbolsAddLate(&table, 0x3000, 0x10, SYMBOL_FUNCTION, "after", 5);
    symbolsAddLate(&table, 0x800, 0x10, SYMBOL_FUNCTION, "before", 6);
    CHECK_EQUAL(nameAt(0x300f), "after");
    CHECK_EQUAL(nameAt(0x3010), "none");
    CHECK_EQUAL(nameAt(0x800), "before");
    CHECK_EQUAL(nameAt(0x101f), "a");
    CHECK_EQUAL(nameAt(0x2000), "last");
    CHECK_EQUAL(nameAt(0x2001), "none");
}

TEST(anEmptyTableHoldsNothing) {
    start();
    symbolsFinish(&table);
    CHECK_EQUAL(nameAt(0x1000), "none");
}

// Linux's %pS: the symbol holding the address, name+0xoffset/0xsize, the offset 0x0 spelled out; false and nothing
// written when no symbol holds it.
TEST(anAddressIsDescribedAsLinuxsPercentPS) {
    start();
    add(0x1000, 0x20, SYMBOL_FUNCTION, "cpuWaitForInterrupt");
    symbolsFinish(&table);
    char text[64] = "untouched";
    CHECK(symbolsDescribe(text, sizeof(text), &table, 0x1006));
    CHECK_EQUAL(text, "cpuWaitForInterrupt+0x6/0x20");
    CHECK(symbolsDescribe(text, sizeof(text), &table, 0x1000));
    CHECK_EQUAL(text, "cpuWaitForInterrupt+0x0/0x20");
    strcpy(text, "untouched");
    CHECK(!symbolsDescribe(text, sizeof(text), &table, 0x2000));
    CHECK_EQUAL(text, "untouched");
    CHECK(!symbolsDescribe(text, sizeof(text), nullptr, 0x1006));
}
