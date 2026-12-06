// ELF64 files read as untrusted input: the symbols of the kernel's own (docs/research/LOGGING.md), and a program's
// headers checked into a plan for loading (docs/research/ELF.md). Field offsets and numbers are the ELF-64 format's,
// named as Linux's include/uapi/linux/elf.h.
#pragma once

#include "lib/symbols.h"

#include <stddef.h>
#include <stdint.h>

// Adds the defined, named function and data symbols of an ELF64 little-endian x86-64 file to table and finishes it,
// every offset, size and name checked against the file first. 0, or -ENOEXEC for a file that is not such a one, or
// whose section headers, symbol table or string table do not lie inside it: then nothing is added. Its first
// symbol table counts; the string table must end in '\0', so every name ends inside it.
int elfReadSymbols(const uint8_t *file, size_t size, struct SymbolTable *table);

static constexpr uint16_t ET_EXEC = 2;
static constexpr uint16_t ET_DYN = 3;
static constexpr uint32_t PF_X = 1;
static constexpr uint32_t PF_W = 2;
static constexpr uint32_t PF_R = 4;

static constexpr size_t ELF_HEADER_SIZE = 64;
static constexpr size_t ELF_PROGRAM_HEADER_SIZE = 56;
// Linux's limit (load_elf_phdrs): the header table in one 4 KiB page, so at most 73.
static constexpr size_t ELF_PROGRAM_HEADERS_MAX = 4096 / ELF_PROGRAM_HEADER_SIZE;

// What the 64-byte header says: the type, the entry, where the program headers lie and how many.
struct ElfHeader {
    uint16_t type;
    uint64_t entry;
    uint64_t programHeadersAt;
    uint16_t programHeaderCount;
};

// A PT_LOAD: memorySize bytes at address, the first fileSize from the file at fileOffset, the rest zero; rights in
// flags (PF_R, PF_W, PF_X). Addresses are before the load bias of an ET_DYN.
struct ElfSegment {
    uint64_t address;
    uint64_t fileOffset;
    uint64_t fileSize;
    uint64_t memorySize;
    uint32_t flags;
};

// A checked program: its segments sorted, on no page in common; programHeaders is AT_PHDR's address (Linux's, from
// the segment whose file bytes hold the table; 0 when none does); alignment the largest power-of-two p_align, at
// least a page, for an ET_DYN's base.
struct ElfProgram {
    uint16_t type;
    uint64_t entry;
    uint64_t programHeaders;
    uint16_t programHeaderCount;
    bool executableStack;
    uint64_t alignment;
    size_t segmentCount;
    struct ElfSegment segments[ELF_PROGRAM_HEADERS_MAX];
};

// The first ELF_HEADER_SIZE bytes of a file of fileSize bytes: an ELF64 little-endian x86-64 program (ET_EXEC or
// ET_DYN) whose program header table, 1 to 73 entries of 56 bytes, lies inside the file. 0, or -ENOEXEC as Linux's
// load_elf_binary.
int elfCheckHeader(const uint8_t *bytes, uint64_t fileSize, struct ElfHeader *header);

// The program header table header names (programHeaderCount entries, read from programHeadersAt) checked into
// program, for a space whose user addresses end at userEnd. 0; -EINVAL as Linux (a segment's file part past its
// size, its offset and address apart within a page, an ET_EXEC's segment or entry past userEnd, no PT_LOAD) and
// where it is stricter (segments unsorted or on one page, an alignment over 1 GiB); -ENOEXEC for a segment's file
// part outside the file, or a PT_INTERP, until dynamic programs load.
int elfCheckSegments(const struct ElfHeader *header, const uint8_t *programHeaders, uint64_t fileSize, uint64_t userEnd,
                     struct ElfProgram *program);
