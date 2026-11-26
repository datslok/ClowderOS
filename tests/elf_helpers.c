#include "elf_helpers.h"

#include <string.h>

const char elfFakeStrings[ELF_FAKE_STRINGS_SIZE] = "\0main\0counter\0section\0undefined\0absolute\0none_type";
uint8_t elfFake[ELF_FAKE_SIZE];
size_t elfFakeSymbolCount;

void elfFakePut(size_t at, uint64_t value, size_t bytes) {
    for (size_t index = 0; index < bytes; index++) {
        elfFake[at + index] = (uint8_t)(value >> (8 * index));
    }
}

void elfFakeSectionHeader(size_t index, uint32_t type, uint64_t offset, uint64_t size, uint32_t link,
                          uint64_t entrySize) {
    size_t at = ELF_FAKE_SECTIONS_AT + index * ELF_FAKE_SECTION_HEADER_SIZE;
    elfFakePut(at + 4, type, 4);
    elfFakePut(at + 24, offset, 8);
    elfFakePut(at + 32, size, 8);
    elfFakePut(at + 40, link, 4);
    elfFakePut(at + 56, entrySize, 8);
}

// Symbol info: binding in the high four bits, type in the low.
void elfFakeSymbol(uint32_t name, uint8_t type, uint16_t section, uint64_t value, uint64_t size) {
    size_t at = ELF_FAKE_SYMBOLS_AT + elfFakeSymbolCount * ELF_FAKE_SYMBOL_SIZE;
    elfFakePut(at, name, 4);
    elfFakePut(at + 4, (1u << 4) | type, 1);
    elfFakePut(at + 6, section, 2);
    elfFakePut(at + 8, value, 8);
    elfFakePut(at + 16, size, 8);
    elfFakeSymbolCount++;
    elfFakeSectionHeader(1, 2, ELF_FAKE_SYMBOLS_AT, elfFakeSymbolCount * ELF_FAKE_SYMBOL_SIZE, 2, ELF_FAKE_SYMBOL_SIZE);
}

// An ELF64 little-endian x86-64 file with the kernel's kinds of symbols: index 0 empty, as every symbol table's.
void elfFakeMake(void) {
    memset(elfFake, 0, sizeof(elfFake));
    elfFake[0] = 0x7f;
    elfFake[1] = 'E';
    elfFake[2] = 'L';
    elfFake[3] = 'F';
    elfFake[4] = 2;
    elfFake[5] = 1;
    elfFake[6] = 1;
    elfFakePut(16, 2, 2);
    elfFakePut(18, 62, 2);
    elfFakePut(20, 1, 4);
    elfFakePut(40, ELF_FAKE_SECTIONS_AT, 8);
    elfFakePut(52, ELF_FAKE_HEADER_SIZE, 2);
    elfFakePut(58, ELF_FAKE_SECTION_HEADER_SIZE, 2);
    elfFakePut(60, 3, 2);
    memcpy(elfFake + ELF_FAKE_STRINGS_AT, elfFakeStrings, ELF_FAKE_STRINGS_SIZE);
    elfFakeSectionHeader(2, 3, ELF_FAKE_STRINGS_AT, ELF_FAKE_STRINGS_SIZE, 0, 0);
    elfFakeSectionHeader(3, 3, ELF_FAKE_STRINGS_AT, ELF_FAKE_STRINGS_SIZE, 0, 0);
    elfFakeSymbolCount = 0;
    elfFakeSymbol(0, 0, 0, 0, 0);
    elfFakeSymbol(ELF_FAKE_MAIN, 2, 1, 0xffffffff80001000, 0x30);
    elfFakeSymbol(ELF_FAKE_COUNTER, 1, 3, 0xffffffff80010000, 8);
    elfFakeSymbol(ELF_FAKE_SECTION, 3, 1, 0xffffffff80000000, 0);
    elfFakeSymbol(ELF_FAKE_UNDEFINED, 2, 0, 0, 0);
    elfFakeSymbol(ELF_FAKE_ABSOLUTE, 2, 0xfff1, 0xffffffff80000000, 0);
    elfFakeSymbol(ELF_FAKE_NONE_TYPE, 0, 1, 0xffffffff80002000, 0);
    elfFakeSymbol(0, 2, 1, 0xffffffff80003000, 0x10);
}
