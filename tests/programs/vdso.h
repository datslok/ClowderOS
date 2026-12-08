// The vDSO found and searched as a libc does (musl's src/internal/vdso.c): by AT_SYSINFO_EHDR, its program headers, its
// dynamic section, the old hash table's count of symbols, and the version of each name.
#pragma once

#include <stdint.h>

struct VdsoHeader {
    unsigned char ident[16];
    uint16_t type;
    uint16_t machine;
    uint32_t version;
    uint64_t entry;
    uint64_t programHeaders;
    uint64_t sections;
    uint32_t flags;
    uint16_t headerSize;
    uint16_t programHeaderSize;
    uint16_t programHeaderCount;
    uint16_t sectionHeaderSize;
    uint16_t sectionHeaderCount;
};

struct VdsoProgramHeader {
    uint32_t type;
    uint32_t flags;
    uint64_t offset;
    uint64_t address;
    uint64_t physical;
    uint64_t fileSize;
    uint64_t memorySize;
    uint64_t alignment;
};

struct VdsoSymbol {
    uint32_t name;
    uint8_t info;
    uint8_t other;
    uint16_t section;
    uint64_t value;
    uint64_t size;
};

// Elf64_Verdef, its first name (Elf64_Verdaux) at firstName.
struct VdsoVersion {
    uint16_t version;
    uint16_t flags;
    uint16_t index;
    uint16_t nameCount;
    uint32_t hash;
    uint32_t firstName;
    uint32_t next;
};

// The value of key in the auxiliary vector above stack's arguments and environment, 0 without.
static inline uint64_t auxiliaryValue(const uint64_t *stack, uint64_t key) {
    const uint64_t *word = stack + 1 + stack[0] + 1;
    while (*word != 0) {
        word++;
    }
    for (word++; word[0] != 0; word += 2) {
        if (word[0] == key) {
            return word[1];
        }
    }
    return 0;
}

static inline uint64_t vdsoAddress(const uint64_t *stack) {
    return auxiliaryValue(stack, 33);
}

static inline bool textsMatch(const char *left, const char *right) {
    while (*left != '\0' && *left == *right) {
        left++;
        right++;
    }
    return *left == *right;
}

// The dynamic section's value for tag, 0 without. Addresses in it are the file's, as nothing relocates it.
static inline uint64_t vdsoDynamic(uint64_t vdso, uint64_t tag) {
    const struct VdsoHeader *header = (const struct VdsoHeader *)vdso;
    const struct VdsoProgramHeader *program = (const struct VdsoProgramHeader *)(vdso + header->programHeaders);
    for (unsigned index = 0; index < header->programHeaderCount; index++) {
        if (program[index].type != 2) {
            continue;
        }
        for (const uint64_t *pair = (const uint64_t *)(vdso + program[index].offset); pair[0] != 0; pair += 2) {
            if (pair[0] == tag) {
                return pair[1];
            }
        }
    }
    return 0;
}

// Whether the symbol's version, index, is LINUX_2.6.
static inline bool vdsoVersionMatches(uint64_t vdso, uint16_t index) {
    const char *strings = (const char *)(vdso + vdsoDynamic(vdso, 5));
    const struct VdsoVersion *version = (const struct VdsoVersion *)(vdso + vdsoDynamic(vdso, 0x6ffffffc));
    while ((version->flags & 1) != 0 || version->index != (index & 0x7fff)) {
        if (version->next == 0) {
            return false;
        }
        version = (const struct VdsoVersion *)((uint64_t)version + version->next);
    }
    const uint32_t *name = (const uint32_t *)((uint64_t)version + version->firstName);
    return textsMatch(strings + *name, "LINUX_2.6");
}

// The function's address, 0 when there is none of that name and version.
static inline uint64_t vdsoFind(uint64_t vdso, const char *name) {
    const char *strings = (const char *)(vdso + vdsoDynamic(vdso, 5));
    const struct VdsoSymbol *symbols = (const struct VdsoSymbol *)(vdso + vdsoDynamic(vdso, 6));
    const uint32_t *hash = (const uint32_t *)(vdso + vdsoDynamic(vdso, 4));
    const uint16_t *versions = (const uint16_t *)(vdso + vdsoDynamic(vdso, 0x6ffffff0));
    for (uint32_t index = 0; index < hash[1]; index++) {
        bool function = (symbols[index].info & 0xf) == 2 && symbols[index].section != 0;
        if (function && textsMatch(strings + symbols[index].name, name) && vdsoVersionMatches(vdso, versions[index])) {
            return vdso + symbols[index].value;
        }
    }
    return 0;
}
