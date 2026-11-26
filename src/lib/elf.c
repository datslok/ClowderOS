#include "lib/elf.h"

#include "lib/errno.h"

// The ELF-64 format's numbers and offsets, as include/uapi/linux/elf.h names them.
static constexpr uint8_t ELFCLASS64 = 2;
static constexpr uint8_t ELFDATA2LSB = 1;
static constexpr uint16_t EM_X86_64 = 62;
static constexpr uint32_t SHT_SYMTAB = 2;
static constexpr uint32_t SHT_STRTAB = 3;
static constexpr uint8_t STT_OBJECT = 1;
static constexpr uint8_t STT_FUNC = 2;
static constexpr uint16_t SHN_UNDEF = 0;
static constexpr uint16_t SHN_LORESERVE = 0xff00;

static constexpr size_t EHDR_SIZE = 64;
static constexpr size_t SHDR_SIZE = 64;
static constexpr size_t SYM_SIZE = 24;

static constexpr size_t EI_CLASS = 4;
static constexpr size_t EI_DATA = 5;
static constexpr size_t E_MACHINE = 18;
static constexpr size_t E_SHOFF = 40;
static constexpr size_t E_SHENTSIZE = 58;
static constexpr size_t E_SHNUM = 60;
static constexpr size_t SH_TYPE = 4;
static constexpr size_t SH_OFFSET = 24;
static constexpr size_t SH_SIZE = 32;
static constexpr size_t SH_LINK = 40;
static constexpr size_t SH_ENTSIZE = 56;
static constexpr size_t ST_NAME = 0;
static constexpr size_t ST_INFO = 4;
static constexpr size_t ST_SHNDX = 6;
static constexpr size_t ST_VALUE = 8;
static constexpr size_t ST_SIZE = 16;

// A little-endian field, a byte at a time: the file need not be aligned, and nothing here calls memcpy.
static uint64_t field(const uint8_t *at, size_t bytes) {
    uint64_t value = 0;
    for (size_t index = 0; index < bytes; index++) {
        value |= (uint64_t)at[index] << (8 * index);
    }
    return value;
}

// Whether offset to offset + length lies inside a file of size bytes, no sum wrapping.
static bool inside(uint64_t offset, uint64_t length, size_t size) {
    return offset <= size && length <= size - offset;
}

static bool isElf64ForX86(const uint8_t *file, size_t size) {
    return size >= EHDR_SIZE && file[0] == 0x7f && file[1] == 'E' && file[2] == 'L' && file[3] == 'F' &&
           file[EI_CLASS] == ELFCLASS64 && file[EI_DATA] == ELFDATA2LSB && field(file + E_MACHINE, 2) == EM_X86_64 &&
           field(file + E_SHENTSIZE, 2) == SHDR_SIZE;
}

struct Section {
    uint32_t type;
    uint64_t offset;
    uint64_t size;
    uint32_t link;
    uint64_t entrySize;
};

static struct Section section(const uint8_t *headers, size_t index) {
    const uint8_t *at = headers + index * SHDR_SIZE;
    return (struct Section){
        .type = (uint32_t)field(at + SH_TYPE, 4),
        .offset = field(at + SH_OFFSET, 8),
        .size = field(at + SH_SIZE, 8),
        .link = (uint32_t)field(at + SH_LINK, 4),
        .entrySize = field(at + SH_ENTSIZE, 8),
    };
}

// The symbol and string tables, both checked: whole 24-byte entries, inside the file, names ending inside theirs.
static int findTables(const uint8_t *file, size_t size, struct Section *symbols, struct Section *strings) {
    uint64_t sectionCount = field(file + E_SHNUM, 2);
    uint64_t headersAt = field(file + E_SHOFF, 8);
    if (!inside(headersAt, sectionCount * SHDR_SIZE, size)) {
        return -ENOEXEC;
    }
    const uint8_t *headers = file + headersAt;
    size_t index = 0;
    while (index < sectionCount && section(headers, index).type != SHT_SYMTAB) {
        index++;
    }
    if (index == sectionCount) {
        return -ENOEXEC;
    }
    *symbols = section(headers, index);
    if (symbols->entrySize != SYM_SIZE || symbols->size % SYM_SIZE != 0 ||
        !inside(symbols->offset, symbols->size, size) || symbols->link >= sectionCount) {
        return -ENOEXEC;
    }
    *strings = section(headers, symbols->link);
    if (strings->type != SHT_STRTAB || strings->size == 0 || !inside(strings->offset, strings->size, size) ||
        file[strings->offset + strings->size - 1] != '\0') {
        return -ENOEXEC;
    }
    return 0;
}

static size_t nameLength(const char *name) {
    size_t length = 0;
    while (name[length] != '\0') {
        length++;
    }
    return length;
}

// Every name inside the string table first, so a bad file adds nothing.
static bool namesInside(const uint8_t *file, const struct Section *symbols, const struct Section *strings) {
    for (uint64_t at = 0; at < symbols->size; at += SYM_SIZE) {
        if (field(file + symbols->offset + at + ST_NAME, 4) >= strings->size) {
            return false;
        }
    }
    return true;
}

// Defined (not undefined, absolute or another special section), named, a function or data.
static bool isKept(const uint8_t *entry, enum SymbolKind *kind) {
    uint8_t type = entry[ST_INFO] & 0xf;
    uint64_t sectionIndex = field(entry + ST_SHNDX, 2);
    if (field(entry + ST_NAME, 4) == 0 || sectionIndex == SHN_UNDEF || sectionIndex >= SHN_LORESERVE) {
        return false;
    }
    if (type == STT_FUNC || type == STT_OBJECT) {
        *kind = type == STT_FUNC ? SYMBOL_FUNCTION : SYMBOL_DATA;
        return true;
    }
    return false;
}

int elfReadSymbols(const uint8_t *file, size_t size, struct SymbolTable *table) {
    if (!isElf64ForX86(file, size)) {
        return -ENOEXEC;
    }
    struct Section symbols;
    struct Section strings;
    int error = findTables(file, size, &symbols, &strings);
    if (error != 0 || !namesInside(file, &symbols, &strings)) {
        return -ENOEXEC;
    }
    const char *names = (const char *)file + strings.offset;
    for (uint64_t at = 0; at < symbols.size; at += SYM_SIZE) {
        const uint8_t *entry = file + symbols.offset + at;
        enum SymbolKind kind;
        if (isKept(entry, &kind)) {
            const char *name = names + field(entry + ST_NAME, 4);
            symbolsAdd(table, field(entry + ST_VALUE, 8), field(entry + ST_SIZE, 8), kind, name, nameLength(name));
        }
    }
    symbolsFinish(table);
    return 0;
}
