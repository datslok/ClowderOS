#include "elf_program_helpers.h"

#include "lib/bytes.h"
#include "lib/elf.h"

uint8_t programFile[PROGRAM_FILE_ROOM];

void programPutHeader(size_t index, uint32_t type, uint32_t flags, uint64_t offset, uint64_t address, uint64_t fileSize,
                      uint64_t memorySize, uint64_t align) {
    uint8_t *at = programFile + ELF_HEADER_SIZE + index * ELF_PROGRAM_HEADER_SIZE;
    store32(at, type);
    store32(at + 4, flags);
    store64(at + 8, offset);
    store64(at + 16, address);
    store64(at + 24, address);
    store64(at + 32, fileSize);
    store64(at + 40, memorySize);
    store64(at + 48, align);
}

void programSetCount(size_t count) {
    store16(programFile + 56, (uint16_t)count);
}

void programMake(void) {
    memset(programFile, 0, sizeof programFile);
    for (size_t at = 0x1000; at < sizeof programFile; at++) {
        programFile[at] = (uint8_t)(at + 1);
    }
    memcpy(programFile, "\x7f" "ELF", 4);
    programFile[4] = 2;
    programFile[5] = 1;
    programFile[6] = 1;
    store16(programFile + 16, ET_EXEC);
    store16(programFile + 18, 62);
    store32(programFile + 20, 1);
    store64(programFile + 24, PROGRAM_ENTRY);
    store64(programFile + 32, ELF_HEADER_SIZE);
    store16(programFile + 52, ELF_HEADER_SIZE);
    store16(programFile + 54, ELF_PROGRAM_HEADER_SIZE);
    programPutHeader(0, PT_LOAD, PF_R, 0, 0x400000, 0x200, 0x200, 0x1000);
    programPutHeader(1, PT_LOAD, PF_R | PF_X, 0x1000, 0x401000, 0x80, 0x80, 0x1000);
    programPutHeader(2, PT_LOAD, PF_R | PF_W, 0x2010, 0x402010, 0xf0, 0x3000, 0x1000);
    programPutHeader(3, PT_GNU_STACK, PF_R | PF_W, 0, 0, 0, 0, 16);
    programSetCount(4);
}
