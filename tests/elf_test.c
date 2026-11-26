#include "elf_helpers.h"
#include "lib/elf.h"
#include "lib/errno.h"
#include "test.h"

// The kernel ELF's symbol table, read as untrusted input: every offset, size and name checked against the file
// (ELF-64 Object File Format; Linux's numbers in include/uapi/linux/elf.h). The file is tests/elf_helpers.h's.

static struct Symbol entries[16];
static char names[256];
static struct SymbolTable table;

static int read(size_t size) {
    symbolsInit(&table, entries, sizeof(entries) / sizeof(entries[0]), names, sizeof(names));
    return elfReadSymbols(elfFake, size, &table);
}

// Defined, named functions and data are kept, sorted; sections, files, untyped and absolute symbols, undefined ones
// and nameless ones are not.
TEST(functionsAndDataAreRead) {
    elfFakeMake();
    REQUIRE_EQUAL(read(ELF_FAKE_SIZE), 0);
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
    elfFakeMake();
    checkRefused(ELF_FAKE_HEADER_SIZE - 1);
    for (size_t index = 0; index < 4; index++) {
        elfFakeMake();
        elfFake[index] ^= 0x20;
        checkRefused(ELF_FAKE_SIZE);
    }
    elfFakeMake();
    elfFake[4] = 1;
    checkRefused(ELF_FAKE_SIZE);
    elfFakeMake();
    elfFake[5] = 2;
    checkRefused(ELF_FAKE_SIZE);
    elfFakeMake();
    elfFakePut(18, 3, 2);
    checkRefused(ELF_FAKE_SIZE);
    elfFakeMake();
    elfFakePut(58, 40, 2);
    checkRefused(ELF_FAKE_SIZE);
}

// The section headers must lie inside the file, with no sum wrapping around.
TEST(sectionHeadersPastTheFileAreRefused) {
    elfFakeMake();
    checkRefused(ELF_FAKE_SECTIONS_AT + 3 * ELF_FAKE_SECTION_HEADER_SIZE - 1);
    elfFakePut(40, UINT64_MAX - 63, 8);
    checkRefused(ELF_FAKE_SIZE);
    elfFakeMake();
    elfFakePut(60, 0xffff, 2);
    checkRefused(ELF_FAKE_SIZE);
}

TEST(aFileWithoutASymbolTableIsRefused) {
    elfFakeMake();
    elfFakeSectionHeader(1, 1, ELF_FAKE_SYMBOLS_AT, elfFakeSymbolCount * ELF_FAKE_SYMBOL_SIZE, 2, ELF_FAKE_SYMBOL_SIZE);
    checkRefused(ELF_FAKE_SIZE);
}

// The symbol table: 24-byte entries, whole ones, inside the file; its string table a real one.
TEST(aBadSymbolTableIsRefused) {
    elfFakeMake();
    elfFakeSectionHeader(1, 2, ELF_FAKE_SYMBOLS_AT, elfFakeSymbolCount * ELF_FAKE_SYMBOL_SIZE, 2, 16);
    checkRefused(ELF_FAKE_SIZE);
    elfFakeSectionHeader(1, 2, ELF_FAKE_SYMBOLS_AT, elfFakeSymbolCount * ELF_FAKE_SYMBOL_SIZE - 1, 2,
                         ELF_FAKE_SYMBOL_SIZE);
    checkRefused(ELF_FAKE_SIZE);
    elfFakeSectionHeader(1, 2, ELF_FAKE_SYMBOLS_AT, ELF_FAKE_SIZE, 2, ELF_FAKE_SYMBOL_SIZE);
    checkRefused(ELF_FAKE_SIZE);
    elfFakeSectionHeader(1, 2, UINT64_MAX - 7, 24, 2, ELF_FAKE_SYMBOL_SIZE);
    checkRefused(ELF_FAKE_SIZE);
    // 2^64 - 16 bytes, whole entries: offset plus size wraps around to 112.
    elfFakeSectionHeader(1, 2, ELF_FAKE_SYMBOLS_AT, 0 - (uint64_t)16, 2, ELF_FAKE_SYMBOL_SIZE);
    checkRefused(ELF_FAKE_SIZE);
    elfFakeSectionHeader(1, 2, ELF_FAKE_SYMBOLS_AT, elfFakeSymbolCount * ELF_FAKE_SYMBOL_SIZE, 3, ELF_FAKE_SYMBOL_SIZE);
    checkRefused(ELF_FAKE_SIZE);
    elfFakeSectionHeader(1, 2, ELF_FAKE_SYMBOLS_AT, elfFakeSymbolCount * ELF_FAKE_SYMBOL_SIZE, 0, ELF_FAKE_SYMBOL_SIZE);
    checkRefused(ELF_FAKE_SIZE);
    elfFakeSectionHeader(1, 2, ELF_FAKE_SYMBOLS_AT, elfFakeSymbolCount * ELF_FAKE_SYMBOL_SIZE, 1, ELF_FAKE_SYMBOL_SIZE);
    checkRefused(ELF_FAKE_SIZE);
}

// The string table inside the file and ending in '\0', so every name ends inside it; every name starting inside it.
TEST(aBadStringTableIsRefused) {
    elfFakeMake();
    elfFakeSectionHeader(2, 3, ELF_FAKE_STRINGS_AT, ELF_FAKE_SIZE, 0, 0);
    checkRefused(ELF_FAKE_SIZE);
    elfFakeMake();
    elfFakeSectionHeader(2, 3, ELF_FAKE_STRINGS_AT, ELF_FAKE_STRINGS_SIZE - 1, 0, 0);
    checkRefused(ELF_FAKE_SIZE);
    elfFakeMake();
    elfFakeSymbol(ELF_FAKE_STRINGS_SIZE, 2, 1, 0xffffffff80004000, 1);
    checkRefused(ELF_FAKE_SIZE);
}
