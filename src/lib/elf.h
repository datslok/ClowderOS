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

// The auxiliary vector's keys, as include/uapi/linux/auxvec.h numbers them.
static constexpr uint64_t AT_NULL = 0;
static constexpr uint64_t AT_PHDR = 3;
static constexpr uint64_t AT_PHENT = 4;
static constexpr uint64_t AT_PHNUM = 5;
static constexpr uint64_t AT_PAGESZ = 6;
static constexpr uint64_t AT_BASE = 7;
static constexpr uint64_t AT_FLAGS = 8;
static constexpr uint64_t AT_ENTRY = 9;
static constexpr uint64_t AT_UID = 11;
static constexpr uint64_t AT_EUID = 12;
static constexpr uint64_t AT_GID = 13;
static constexpr uint64_t AT_EGID = 14;
static constexpr uint64_t AT_PLATFORM = 15;
static constexpr uint64_t AT_HWCAP = 16;
static constexpr uint64_t AT_CLKTCK = 17;
static constexpr uint64_t AT_SECURE = 23;
static constexpr uint64_t AT_RANDOM = 25;
static constexpr uint64_t AT_HWCAP2 = 26;
static constexpr uint64_t AT_RSEQ_FEATURE_SIZE = 27;
static constexpr uint64_t AT_RSEQ_ALIGN = 28;
static constexpr uint64_t AT_EXECFN = 31;
static constexpr uint64_t AT_SYSINFO_EHDR = 33;
static constexpr uint64_t AT_MINSIGSTKSZ = 51;

// Linux's MAX_ARG_STRLEN (include/uapi/linux/binfmts.h): an argument or environment string, its '\0' counted.
static constexpr size_t ELF_STRING_MAX = 32 * 4096;
// Linux's MAX_ARG_STRINGS: arguments, and environment strings, each at most this many.
static constexpr size_t ELF_STRINGS_MAX = 0x7fffffff;
// arch_align_stack's random shift is below this.
static constexpr uint32_t ELF_STACK_SHIFT_MAX = 8192;

// What a new program's initial stack holds: its strings, and the auxiliary vector's values, addresses with the
// load bias added. random and shift are the caller's, so tests can fix them; shift below ELF_STACK_SHIFT_MAX.
// stackLimit is RLIMIT_STACK's soft limit, which bounds the strings.
struct ElfStackInfo {
    const char *const *arguments;
    size_t argumentCount;
    const char *const *environment;
    size_t environmentCount;
    const char *fileName;
    uint64_t entry;
    uint64_t programHeaders;
    uint16_t programHeaderCount;
    uint64_t interpreterBase;
    // The vDSO's first byte (AT_SYSINFO_EHDR); 0 for none, then the vector has no such pair, as Linux's.
    uint64_t vdso;
    uint64_t hardwareCaps;
    uint64_t hardwareCaps2;
    uint64_t signalStackMin;
    uint32_t uid;
    uint32_t euid;
    uint32_t gid;
    uint32_t egid;
    bool secure;
    uint8_t random[16];
    uint32_t shift;
    uint64_t stackLimit;
};

// The bytes an exec's strings and their pointers may take under a stack limit of stackLimit, as Linux's
// bprm_stack_limits: a quarter of it, at most 6 MiB, at least 128 KiB.
uint64_t elfArgumentSpace(uint64_t stackLimit);

// Linux's checks before an exec copies anything (bprm_stack_limits, copy_strings): 0 and the most bytes
// elfBuildStack can take for info, or -E2BIG for a string over ELF_STRING_MAX, too many strings, or strings and
// pointers over elfArgumentSpace. Costs the strings' bytes, stopping at the first past the space.
int elfStackMeasure(const struct ElfStackInfo *info, uint64_t *size);

// The initial stack of Linux's fs/exec.c and create_elf_tables, built in buffer, which stands for the user addresses
// from stackTop - bufferSize to stackTop (bufferSize at most stackTop). From the top: 8 zero bytes, the file name,
// the environment's and the arguments' strings, "x86_64", the random bytes, then from the returned stackPointer,
// 16-aligned: argc, argv, NULL, envp, NULL and the auxiliary vector. No arguments: an empty argv[0], argc 1, as Linux.
// Gaps are zeroed. Costs the strings' bytes. 0; -E2BIG as elfStackMeasure, or when it does not fit in the buffer
// (elfStackMeasure's size always does), then the buffer is undefined.
int elfBuildStack(const struct ElfStackInfo *info, uint8_t *buffer, size_t bufferSize, uint64_t stackTop,
                  uint64_t *stackPointer);
