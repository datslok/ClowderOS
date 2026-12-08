// A program file loaded into a new address space, as Linux v6.12's load_elf_binary and do_execveat_common
// (docs/research/ELF.md): its headers checked (lib/elf.h), its segments copied in, its stack built, every address
// chosen by Linux's formulas. Pure: memory, random words and buffers come through the caller's context, so the
// Windows tests run it on fake pages.
#pragma once

#include "lib/elf.h"
#include "mm/address_space.h"

#include <stddef.h>
#include <stdint.h>

// The random words a load draws: the mmap base's, the stack top's and its sub-page shift, the break's, the stack
// tables' shift, and AT_RANDOM's 16 bytes.
enum ExecRandom {
    EXEC_RANDOM_MMAP,
    EXEC_RANDOM_STACK,
    EXEC_RANDOM_STACK_ALIGN,
    EXEC_RANDOM_BREAK,
    EXEC_RANDOM_TABLES,
    EXEC_RANDOM_BYTES,
    EXEC_RANDOM_WORDS = EXEC_RANDOM_BYTES + 2,
};

// Where a program's parts go: mmap's top-down search starts at mmapBase, its bottom-up fallback at mmapLegacyBase, the
// stack ends at stackTop, an ET_DYN's addresses are moved by bias (0 for ET_EXEC), and the break starts at brk.
struct ExecLayout {
    uint64_t mmapBase;
    uint64_t mmapLegacyBase;
    uint64_t stackTop;
    uint64_t bias;
    uint64_t brk;
};

// Linux's layout for program under a stack limit of stackLimit, from random's words; randomize false is Linux's
// norandmaps (no word used). 0; -ENOMEM for an ET_DYN with no room below the mmap base.
int execPickLayout(const struct ElfProgram *program, uint64_t stackLimit, bool randomize,
                   const uint64_t random[EXEC_RANDOM_WORDS], struct ExecLayout *layout);

// The vDSO's mappings (docs/architecture/vdso.md), side by side in a program: its data, then the library.
struct ExecVdso {
    struct SpecialMapping data;
    struct SpecialMapping code;
};

// What a load needs besides the file: user memory, random words, a buffer, and what the auxiliary vector tells.
struct ExecContext {
    const struct AddressSpaceMemory *memory;
    void (*random)(void *context, uint64_t words[EXEC_RANDOM_WORDS]);
    // A buffer of size bytes, nullptr when memory runs out; given back with its size once the load ends.
    void *(*allocate)(void *context, size_t size);
    void (*free)(void *context, void *buffer, size_t size);
    void *context;
    // Linux's randomize_va_space: false with norandmaps.
    bool randomize;
    uint64_t hardwareCaps;
    uint64_t hardwareCaps2;
    uint64_t signalStackMin;
    // nullptr for none (vdso=0).
    const struct ExecVdso *vdso;
    // The ids the program runs as, until processes have credentials.
    uint32_t uid;
    uint32_t gid;
};

// The strings a program starts with, and the stack limit (RLIMIT_STACK's soft limit) bounding them.
struct ExecArguments {
    const char *const *arguments;
    size_t argumentCount;
    const char *const *environment;
    size_t environmentCount;
    const char *fileName;
    uint64_t stackLimit;
};

// A loaded program: its space, holding one reference for the caller, where its thread starts (rip, rsp), and where
// its parts went.
struct ExecImage {
    struct AddressSpace *space;
    uint64_t entry;
    uint64_t stackPointer;
    struct ExecLayout layout;
};

// The file of fileSize bytes loaded into a new space, as Linux maps it: the stack's region first, each segment's with
// its rights (none for a segment with none, so touching it faults); only the pages holding the file's bytes and the
// stack's are mapped, the bss and the stack's room left to faults; the space's mmap base, break and data set; the vDSO
// where mmap would put it, its pages mapped.
// 0; the header checks' errors (-ENOEXEC, -EINVAL), -E2BIG for the strings, -EEXIST for a segment over the stack,
// -ENOMEM; past the running process's RLIMIT_AS or RLIMIT_DATA, -E2BIG for the strings, -EFAULT for the stack's room,
// -ENOMEM for a segment; then no space is left. Costs the pages holding the file's bytes and the stack's, and the bytes
// copied.
int execLoad(const struct ExecContext *context, const uint8_t *file, uint64_t fileSize,
             const struct ExecArguments *arguments, struct ExecImage *image);
