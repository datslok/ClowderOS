#include "lib/elf.h"
#include "lib/errno.h"
#include "test.h"

#include <string.h>

// The kernel ELF's symbol table, read as untrusted input: every offset, size and name checked against the file
// (ELF-64 Object File Format; Linux's numbers in include/uapi/linux/elf.h).

static constexpr size_t HEADER_SIZE = 64;
static constexpr size_t SECTION_HEADER_SIZE = 64;
static constexpr size_t SYMBOL_SIZE = 24;

// A made-up file: the header, the string table at 64, the symbol table at 128, three section headers at 512
// (none, .symtab, .strtab), and past them, inside the file but not counted, a fourth: a good string table's, for a
// symbol table naming a section past the last.
static constexpr size_t STRINGS_AT = 64;
static constexpr size_t SYMBOLS_AT = 128;
static constexpr size_t SECTIONS_AT = 512;
static constexpr size_t FILE_SIZE = SECTIONS_AT + 4 * SECTION_HEADER_SIZE;

static const char STRINGS[] = "\0main\0counter\0section\0undefined\0absolute\0none_type";
static constexpr uint32_t MAIN = 1;
static constexpr uint32_t COUNTER = 6;
static constexpr uint32_t SECTION = 14;
static constexpr uint32_t UNDEFINED = 22;
static constexpr uint32_t ABSOLUTE = 32;
static constexpr uint32_t NONE_TYPE = 41;

static uint8_t file[FILE_SIZE];
static size_t symbolCount;
static struct Symbol entries[16];
static char names[256];
static struct SymbolTable table;

static void put(size_t at, uint64_t value, size_t bytes) {
    for (size_t index = 0; index < bytes; index++) {
        file[at + index] = (uint8_t)(value >> (8 * index));
    }
}

static void sectionHeader(size_t index, uint32_t type, uint64_t offset, uint64_t size, uint32_t link,
                          uint64_t entrySize) {
    size_t at = SECTIONS_AT + index * SECTION_HEADER_SIZE;
    put(at + 4, type, 4);
    put(at + 24, offset, 8);
    put(at + 32, size, 8);
    put(at + 40, link, 4);
    put(at + 56, entrySize, 8);
}

// Symbol info: binding in the high four bits, type in the low.
static void symbol(uint32_t name, uint8_t type, uint16_t section, uint64_t value, uint64_t size) {
    size_t at = SYMBOLS_AT + symbolCount * SYMBOL_SIZE;
    put(at, name, 4);
    put(at + 4, (1u << 4) | type, 1);
    put(at + 6, section, 2);
    put(at + 8, value, 8);
    put(at + 16, size, 8);
    symbolCount++;
    sectionHeader(1, 2, SYMBOLS_AT, symbolCount * SYMBOL_SIZE, 2, SYMBOL_SIZE);
}

// An ELF64 little-endian x86-64 file with the kernel's kinds of symbols: index 0 empty, as every symbol table's.
static void makeFile(void) {
    memset(file, 0, sizeof(file));
    file[0] = 0x7f;
    file[1] = 'E';
    file[2] = 'L';
    file[3] = 'F';
    file[4] = 2;
    file[5] = 1;
    file[6] = 1;
    put(16, 2, 2);
    put(18, 62, 2);
    put(20, 1, 4);
    put(40, SECTIONS_AT, 8);
    put(52, HEADER_SIZE, 2);
    put(58, SECTION_HEADER_SIZE, 2);
    put(60, 3, 2);
    memcpy(file + STRINGS_AT, STRINGS, sizeof(STRINGS));
    sectionHeader(2, 3, STRINGS_AT, sizeof(STRINGS), 0, 0);
    sectionHeader(3, 3, STRINGS_AT, sizeof(STRINGS), 0, 0);
    symbolCount = 0;
    symbol(0, 0, 0, 0, 0);
    symbol(MAIN, 2, 1, 0xffffffff80001000, 0x30);
    symbol(COUNTER, 1, 3, 0xffffffff80010000, 8);
    symbol(SECTION, 3, 1, 0xffffffff80000000, 0);
    symbol(UNDEFINED, 2, 0, 0, 0);
    symbol(ABSOLUTE, 2, 0xfff1, 0xffffffff80000000, 0);
    symbol(NONE_TYPE, 0, 1, 0xffffffff80002000, 0);
    symbol(0, 2, 1, 0xffffffff80003000, 0x10);
}

static int read(size_t size) {
    symbolsInit(&table, entries, sizeof(entries) / sizeof(entries[0]), names, sizeof(names));
    return elfReadSymbols(file, size, &table);
}

// Defined, named functions and data are kept, sorted; sections, files, untyped and absolute symbols, undefined ones
// and nameless ones are not.
TEST(functionsAndDataAreRead) {
    makeFile();
    REQUIRE_EQUAL(read(FILE_SIZE), 0);
    REQUIRE_EQUAL(table.count, 2u);
    const struct Symbol *main = symbolsFind(&table, 0xffffffff8000102f);
    REQUIRE(main != nullptr);
    CHECK_EQUAL(symbolsName(&table, main), "main");
    CHECK_EQUAL(main->kind, SYMBOL_FUNCTION);
    CHECK_EQUAL(main->size, 0x30u);
    const struct Symbol *counter = symbolsFind(&table, 0xffffffff80010000);
    REQUIRE(counter != nullptr);
    CHECK_EQUAL(symbolsName(&table, counter), "counter");
    CHECK_EQUAL(counter->kind, SYMBOL_DATA);
}

// Each refusal is -ENOEXEC with nothing read: a file the kernel did not mean is no source of names.
static void checkRefused(size_t size) {
    CHECK_EQUAL(read(size), -ENOEXEC);
    CHECK_EQUAL(table.count, 0u);
}

TEST(aFileThatIsNotAnElf64ForX86IsRefused) {
    makeFile();
    checkRefused(HEADER_SIZE - 1);
    for (size_t index = 0; index < 4; index++) {
        makeFile();
        file[index] ^= 0x20;
        checkRefused(FILE_SIZE);
    }
    makeFile();
    file[4] = 1;
    checkRefused(FILE_SIZE);
    makeFile();
    file[5] = 2;
    checkRefused(FILE_SIZE);
    makeFile();
    put(18, 3, 2);
    checkRefused(FILE_SIZE);
    makeFile();
    put(58, 40, 2);
    checkRefused(FILE_SIZE);
}

// The section headers must lie inside the file, with no sum wrapping around.
TEST(sectionHeadersPastTheFileAreRefused) {
    makeFile();
    checkRefused(SECTIONS_AT + 3 * SECTION_HEADER_SIZE - 1);
    put(40, UINT64_MAX - 63, 8);
    checkRefused(FILE_SIZE);
    makeFile();
    put(60, 0xffff, 2);
    checkRefused(FILE_SIZE);
}

TEST(aFileWithoutASymbolTableIsRefused) {
    makeFile();
    sectionHeader(1, 1, SYMBOLS_AT, symbolCount * SYMBOL_SIZE, 2, SYMBOL_SIZE);
    checkRefused(FILE_SIZE);
}

// The symbol table: 24-byte entries, whole ones, inside the file; its string table a real one.
TEST(aBadSymbolTableIsRefused) {
    makeFile();
    sectionHeader(1, 2, SYMBOLS_AT, symbolCount * SYMBOL_SIZE, 2, 16);
    checkRefused(FILE_SIZE);
    sectionHeader(1, 2, SYMBOLS_AT, symbolCount * SYMBOL_SIZE - 1, 2, SYMBOL_SIZE);
    checkRefused(FILE_SIZE);
    sectionHeader(1, 2, SYMBOLS_AT, FILE_SIZE, 2, SYMBOL_SIZE);
    checkRefused(FILE_SIZE);
    sectionHeader(1, 2, UINT64_MAX - 7, 24, 2, SYMBOL_SIZE);
    checkRefused(FILE_SIZE);
    // 2^64 - 16 bytes, whole entries: offset plus size wraps around to 112.
    sectionHeader(1, 2, SYMBOLS_AT, 0 - (uint64_t)16, 2, SYMBOL_SIZE);
    checkRefused(FILE_SIZE);
    sectionHeader(1, 2, SYMBOLS_AT, symbolCount * SYMBOL_SIZE, 3, SYMBOL_SIZE);
    checkRefused(FILE_SIZE);
    sectionHeader(1, 2, SYMBOLS_AT, symbolCount * SYMBOL_SIZE, 0, SYMBOL_SIZE);
    checkRefused(FILE_SIZE);
    sectionHeader(1, 2, SYMBOLS_AT, symbolCount * SYMBOL_SIZE, 1, SYMBOL_SIZE);
    checkRefused(FILE_SIZE);
}

// The string table inside the file and ending in '\0', so every name ends inside it; every name starting inside it.
TEST(aBadStringTableIsRefused) {
    makeFile();
    sectionHeader(2, 3, STRINGS_AT, FILE_SIZE, 0, 0);
    checkRefused(FILE_SIZE);
    makeFile();
    sectionHeader(2, 3, STRINGS_AT, sizeof(STRINGS) - 1, 0, 0);
    checkRefused(FILE_SIZE);
    makeFile();
    symbol(sizeof(STRINGS), 2, 1, 0xffffffff80004000, 1);
    checkRefused(FILE_SIZE);
}
