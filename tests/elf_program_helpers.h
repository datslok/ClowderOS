// A made-up static program file, for the tests of checking its headers (tests/elf_program_test.c) and of loading it
// (tests/exec_test.c): each header settable to break it.
#pragma once

#include <stddef.h>
#include <stdint.h>

// Program header types, as include/uapi/linux/elf.h numbers them.
static constexpr uint32_t PT_LOAD = 1;
static constexpr uint32_t PT_INTERP = 3;
static constexpr uint32_t PT_GNU_STACK = 0x6474e551;

static constexpr uint64_t PROGRAM_FILE_SIZE = 0x2100;
static constexpr uint64_t PROGRAM_ENTRY = 0x401000;

// The file: the ELF header and program headers, then from offset 0x1000 bytes that are each their offset's low byte
// plus 1, so a byte copied from the wrong place shows; patterned past PROGRAM_FILE_SIZE too, so a read past the
// file's end shows.
static constexpr uint64_t PROGRAM_FILE_ROOM = 0x3000;
extern uint8_t programFile[PROGRAM_FILE_ROOM];

// Program header index.
void programPutHeader(size_t index, uint32_t type, uint32_t flags, uint64_t offset, uint64_t address, uint64_t fileSize,
                      uint64_t memorySize, uint64_t align);

// The header's count of program headers.
void programSetCount(size_t count);

// A static program as linkers lay one out: its headers in the first, read-only segment (0x200 bytes at 0x400000),
// then code (0x80 bytes at 0x401000, the entry), then data (0xf0 bytes at 0x402010) with a bss to 0x405010, then the
// stack's rights (read and write).
void programMake(void);
