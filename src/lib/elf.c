#include "lib/elf.h"

#include "lib/bytes.h"
#include "lib/errno.h"
#include "lib/resource_limit.h"
#include "lib/rseq.h"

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
static constexpr uint32_t PT_LOAD = 1;
static constexpr uint32_t PT_INTERP = 3;
static constexpr uint32_t PT_GNU_STACK = 0x6474e551;

static constexpr size_t SHDR_SIZE = 64;
static constexpr size_t SYM_SIZE = 24;

static constexpr size_t EI_CLASS = 4;
static constexpr size_t EI_DATA = 5;
static constexpr size_t E_TYPE = 16;
static constexpr size_t E_MACHINE = 18;
static constexpr size_t E_ENTRY = 24;
static constexpr size_t E_PHOFF = 32;
static constexpr size_t E_SHOFF = 40;
static constexpr size_t E_PHENTSIZE = 54;
static constexpr size_t E_PHNUM = 56;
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
static constexpr size_t P_TYPE = 0;
static constexpr size_t P_FLAGS = 4;
static constexpr size_t P_OFFSET = 8;
static constexpr size_t P_VADDR = 16;
static constexpr size_t P_FILESZ = 32;
static constexpr size_t P_MEMSZ = 40;
static constexpr size_t P_ALIGN = 48;

// Linux's ELF_MIN_ALIGN: the page the segments are mapped in.
static constexpr uint64_t ELF_PAGE = 4096;
// Ours, FreeBSD's: no alignment past the largest page, so an ET_DYN's base plus its alignment never wraps.
static constexpr uint64_t ELF_ALIGNMENT_MAX = 1ull << 30;

// Whether offset to offset + length lies inside a file of size bytes, no sum wrapping.
static bool inside(uint64_t offset, uint64_t length, uint64_t size) {
    return offset <= size && length <= size - offset;
}

// The magic, 64-bit, little-endian, x86-64: what either reader needs before any field means anything.
static bool isElf64ForX86(const uint8_t *file, uint64_t size) {
    return size >= ELF_HEADER_SIZE && file[0] == 0x7f && file[1] == 'E' && file[2] == 'L' && file[3] == 'F' &&
           file[EI_CLASS] == ELFCLASS64 && file[EI_DATA] == ELFDATA2LSB && load16(file + E_MACHINE) == EM_X86_64;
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
        .type = load32(at + SH_TYPE),
        .offset = load64(at + SH_OFFSET),
        .size = load64(at + SH_SIZE),
        .link = load32(at + SH_LINK),
        .entrySize = load64(at + SH_ENTSIZE),
    };
}

// The symbol and string tables, both checked: whole 24-byte entries, inside the file, names ending inside theirs.
static int findTables(const uint8_t *file, size_t size, struct Section *symbols, struct Section *strings) {
    uint64_t sectionCount = load16(file + E_SHNUM);
    uint64_t headersAt = load64(file + E_SHOFF);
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

// The length of text, looking at no more than most bytes: most when no '\0' is among them (C's strnlen).
static size_t textLength(const char *text, size_t most) {
    size_t length = 0;
    while (length < most && text[length] != '\0') {
        length++;
    }
    return length;
}

// Every name inside the string table first, so a bad file adds nothing.
static bool namesInside(const uint8_t *file, const struct Section *symbols, const struct Section *strings) {
    for (uint64_t at = 0; at < symbols->size; at += SYM_SIZE) {
        if (load32(file + symbols->offset + at + ST_NAME) >= strings->size) {
            return false;
        }
    }
    return true;
}

// Defined (not undefined, absolute or another special section), named, a function or data.
static bool isKept(const uint8_t *entry, enum SymbolKind *kind) {
    uint8_t type = entry[ST_INFO] & 0xf;
    uint64_t sectionIndex = load16(entry + ST_SHNDX);
    if (load32(entry + ST_NAME) == 0 || sectionIndex == SHN_UNDEF || sectionIndex >= SHN_LORESERVE) {
        return false;
    }
    if (type == STT_FUNC || type == STT_OBJECT) {
        *kind = type == STT_FUNC ? SYMBOL_FUNCTION : SYMBOL_DATA;
        return true;
    }
    return false;
}

int elfReadSymbols(const uint8_t *file, size_t size, struct SymbolTable *table) {
    if (!isElf64ForX86(file, size) || load16(file + E_SHENTSIZE) != SHDR_SIZE) {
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
            const char *name = names + load32(entry + ST_NAME);
            symbolsAdd(table, load64(entry + ST_VALUE), load64(entry + ST_SIZE), kind, name,
                       textLength(name, SIZE_MAX));
        }
    }
    symbolsFinish(table);
    return 0;
}

// Class and data are ours: Linux's handler is built for x86-64's own files and does not ask (load_elf_binary).
int elfCheckHeader(const uint8_t *bytes, uint64_t fileSize, struct ElfHeader *header) {
    if (!isElf64ForX86(bytes, fileSize)) {
        return -ENOEXEC;
    }
    uint16_t type = load16(bytes + E_TYPE);
    uint16_t count = load16(bytes + E_PHNUM);
    uint64_t at = load64(bytes + E_PHOFF);
    if ((type != ET_EXEC && type != ET_DYN) || load16(bytes + E_PHENTSIZE) != ELF_PROGRAM_HEADER_SIZE || count == 0 ||
        count > ELF_PROGRAM_HEADERS_MAX || !inside(at, count * ELF_PROGRAM_HEADER_SIZE, fileSize)) {
        return -ENOEXEC;
    }
    *header = (struct ElfHeader){
        .type = type,
        .entry = load64(bytes + E_ENTRY),
        .programHeadersAt = at,
        .programHeaderCount = count,
    };
    return 0;
}

static uint64_t pageStart(uint64_t address) {
    return address & ~(ELF_PAGE - 1);
}

// Linux's checks while mapping (elf_load, vm_mmap), then ours. An ET_DYN's addresses are checked against userEnd
// once its base is known; here only that it fits at all and wraps nowhere.
static int checkSegment(const struct ElfSegment *segment, uint16_t type, uint64_t fileSize, uint64_t userEnd) {
    if (segment->fileSize > segment->memorySize || segment->memorySize > userEnd ||
        segment->address > UINT64_MAX - segment->memorySize) {
        return -EINVAL;
    }
    if (type == ET_EXEC && (segment->address >= userEnd || userEnd - segment->memorySize < segment->address)) {
        return -EINVAL;
    }
    if (segment->fileSize == 0) {
        return 0;
    }
    if ((segment->fileOffset - segment->address) % ELF_PAGE != 0) {
        return -EINVAL;
    }
    // Ours: the bytes are copied from the file, where Linux maps them and a touch past its end faults.
    return inside(segment->fileOffset, segment->fileSize, fileSize) ? 0 : -ENOEXEC;
}

// Ours: sorted, as the ELF spec asks, and no page shared with the one before (FreeBSD's MAP_CHECK_EXCL), where
// Linux lets a later segment overwrite an earlier one's pages.
static bool followsOn(const struct ElfProgram *program, const struct ElfSegment *segment) {
    if (program->segmentCount == 0) {
        return true;
    }
    const struct ElfSegment *last = &program->segments[program->segmentCount - 1];
    uint64_t lastEnd = last->address + last->memorySize;
    // A last page reaching the top of the addresses leaves none to follow, and its round up would wrap.
    return lastEnd <= UINT64_MAX - (ELF_PAGE - 1) && pageStart(segment->address) >= pageStart(lastEnd + ELF_PAGE - 1);
}

static struct ElfSegment segmentAt(const uint8_t *entry) {
    return (struct ElfSegment){
        .address = load64(entry + P_VADDR),
        .fileOffset = load64(entry + P_OFFSET),
        .fileSize = load64(entry + P_FILESZ),
        .memorySize = load64(entry + P_MEMSZ),
        .flags = load32(entry + P_FLAGS),
    };
}

// A PT_LOAD added to the plan: checked, its alignment counted (Linux's maximum_alignment skips one not a power of
// two), AT_PHDR taken from the first whose file bytes hold the header table (load_elf_binary).
static int addSegment(struct ElfProgram *program, const struct ElfHeader *header, const uint8_t *entry,
                      uint64_t fileSize, uint64_t userEnd) {
    struct ElfSegment segment = segmentAt(entry);
    int error = checkSegment(&segment, header->type, fileSize, userEnd);
    if (error != 0) {
        return error;
    }
    if (!followsOn(program, &segment)) {
        return -EINVAL;
    }
    uint64_t align = load64(entry + P_ALIGN);
    if (align != 0 && (align & (align - 1)) == 0 && align > program->alignment) {
        if (align > ELF_ALIGNMENT_MAX) {
            return -EINVAL;
        }
        program->alignment = align;
    }
    uint64_t tableAt = header->programHeadersAt;
    if (program->programHeaders == 0 && segment.fileOffset <= tableAt &&
        tableAt - segment.fileOffset < segment.fileSize) {
        program->programHeaders = tableAt - segment.fileOffset + segment.address;
    }
    program->segments[program->segmentCount++] = segment;
    return 0;
}

int elfCheckSegments(const struct ElfHeader *header, const uint8_t *programHeaders, uint64_t fileSize, uint64_t userEnd,
                     struct ElfProgram *program) {
    *program = (struct ElfProgram){
        .type = header->type,
        .entry = header->entry,
        .programHeaderCount = header->programHeaderCount,
        .alignment = ELF_PAGE,
    };
    if (header->type == ET_EXEC && header->entry >= userEnd) {
        return -EINVAL;
    }
    for (size_t index = 0; index < header->programHeaderCount; index++) {
        const uint8_t *entry = programHeaders + index * ELF_PROGRAM_HEADER_SIZE;
        uint32_t type = load32(entry + P_TYPE);
        int error = 0;
        if (type == PT_INTERP) {
            // Ours until dynamic programs load: Linux would load the loader it names.
            error = -ENOEXEC;
        } else if (type == PT_GNU_STACK) {
            program->executableStack = (load32(entry + P_FLAGS) & PF_X) != 0;
        } else if (type == PT_LOAD) {
            error = addSegment(program, header, entry, fileSize, userEnd);
        }
        if (error != 0) {
            return error;
        }
    }
    // Linux refuses only an ET_DYN with none; an ET_EXEC with none would fault at its entry, so ours refuses both.
    return program->segmentCount == 0 ? -EINVAL : 0;
}

// Linux's ARG_MAX: 32 pages of strings, allowed under any limit.
static constexpr uint64_t ARG_MAX = 32 * 4096;
// Linux's ELF_PLATFORM on x86-64, copied with its '\0'.
static const char PLATFORM[] = "x86_64";
// Linux's USER_HZ, AT_CLKTCK: times() counts hundredths of a second, whatever the kernel's own clock.
static constexpr uint64_t USER_HZ = 100;
// x86-64's vector, AT_NULL's pair included; one less without a vDSO.
static constexpr size_t AUXILIARY_PAIRS = 23;

uint64_t elfArgumentSpace(uint64_t stackLimit) {
    uint64_t space = STACK_LIMIT_DEFAULT / 4 * 3;
    if (stackLimit / 4 < space) {
        space = stackLimit / 4;
    }
    return space > ARG_MAX ? space : ARG_MAX;
}

// The bytes of count strings with their '\0's added to *total, while it stays within space: false for a string over
// ELF_STRING_MAX (copy_strings' valid_arg_len) or the space passed (bprm_hit_stack_limit).
static bool addTexts(const char *const *texts, size_t count, uint64_t space, uint64_t *total) {
    for (size_t index = 0; index < count; index++) {
        uint64_t size = textLength(texts[index], ELF_STRING_MAX) + 1;
        if (size > ELF_STRING_MAX || size > space - *total) {
            return false;
        }
        *total += size;
    }
    return true;
}

int elfStackMeasure(const struct ElfStackInfo *info, uint64_t *size) {
    // The counts first, which also keep the pointers' bytes from wrapping; then room for the pointers and at least
    // a string; then the strings, the file name's and an added empty argv[0] included.
    if (info->argumentCount > ELF_STRINGS_MAX || info->environmentCount > ELF_STRINGS_MAX) {
        return -E2BIG;
    }
    uint64_t argumentCount = info->argumentCount == 0 ? 1 : info->argumentCount;
    uint64_t pointers = (argumentCount + info->environmentCount) * sizeof(uint64_t);
    uint64_t space = elfArgumentSpace(info->stackLimit);
    if (space <= pointers) {
        return -E2BIG;
    }
    space -= pointers;
    uint64_t strings = info->argumentCount == 0 ? 1 : 0;
    if (!addTexts(&info->fileName, 1, space, &strings) ||
        !addTexts(info->environment, info->environmentCount, space, &strings) ||
        !addTexts(info->arguments, info->argumentCount, space, &strings)) {
        return -E2BIG;
    }
    // Each alignment to 16 takes at most 15 bytes: one after the shift, one below the vector.
    uint64_t words = 1 + argumentCount + 1 + info->environmentCount + 1;
    *size = sizeof(uint64_t) + strings + info->shift + 15 + sizeof PLATFORM + sizeof info->random + 15 +
            words * sizeof(uint64_t) + AUXILIARY_PAIRS * 2 * sizeof(uint64_t);
    return 0;
}

// A stack built downward in a buffer standing for the user addresses from bottom: at is the lowest used.
struct StackBuild {
    uint8_t *buffer;
    uint64_t bottom;
    uint64_t at;
};

static uint8_t *bytesAt(const struct StackBuild *stack, uint64_t address) {
    return stack->buffer + (address - stack->bottom);
}

// size more bytes below at, if the buffer holds them.
static bool stackTake(struct StackBuild *stack, uint64_t size) {
    if (stack->at - stack->bottom < size) {
        return false;
    }
    stack->at -= size;
    return true;
}

// at moved down by size, then to a multiple of 16, every byte it passes zeroed, so no stale byte reaches the program.
static bool stackDrop(struct StackBuild *stack, uint64_t size) {
    uint64_t from = stack->at;
    if (!stackTake(stack, size)) {
        return false;
    }
    uint64_t aligned = stack->at & ~15ull;
    if (aligned < stack->bottom) {
        return false;
    }
    stack->at = aligned;
    memset(bytesAt(stack, aligned), 0, from - aligned);
    return true;
}

static bool stackPush(struct StackBuild *stack, const void *bytes, uint64_t size) {
    if (!stackTake(stack, size)) {
        return false;
    }
    memcpy(bytesAt(stack, stack->at), bytes, size);
    return true;
}

// A string with its '\0', its length checked by elfStackMeasure.
static bool pushText(struct StackBuild *stack, const char *text) {
    return stackPush(stack, text, textLength(text, ELF_STRING_MAX) + 1);
}

// Last first, so they lie upward in order (copy_strings).
static bool pushTexts(struct StackBuild *stack, const char *const *texts, size_t count) {
    for (size_t index = count; index > 0; index--) {
        if (!pushText(stack, texts[index - 1])) {
            return false;
        }
    }
    return true;
}

// do_execveat_common's order: the top 8 bytes zero, the file name (AT_EXECFN), the environment, the arguments, and
// an empty argv[0] when there are none.
static bool pushStrings(struct StackBuild *stack, const struct ElfStackInfo *info, uint64_t *fileNameAt) {
    if (!stackPush(stack, &(uint64_t){0}, sizeof(uint64_t)) || !pushText(stack, info->fileName)) {
        return false;
    }
    *fileNameAt = stack->at;
    return pushTexts(stack, info->environment, info->environmentCount) &&
           pushTexts(stack, info->arguments, info->argumentCount) && (info->argumentCount != 0 || pushText(stack, ""));
}

// The pointers to count strings lying upward from *text, which moves past them, as create_elf_tables walks them.
static uint8_t *putPointers(const struct StackBuild *stack, uint8_t *out, uint64_t *text, uint64_t count) {
    for (uint64_t index = 0; index < count; index++, out += sizeof(uint64_t)) {
        store64(out, *text);
        *text += textLength((const char *)bytesAt(stack, *text), ELF_STRING_MAX) + 1;
    }
    return out + sizeof(uint64_t);
}

// create_elf_tables below the strings: the shift, the platform, the random bytes, then from a 16-aligned stack
// pointer argc, argv, NULL, envp, NULL and the auxiliary vector.
static bool pushTables(struct StackBuild *stack, const struct ElfStackInfo *info, uint64_t fileNameAt) {
    uint64_t stringsAt = stack->at;
    if (!stackDrop(stack, info->shift) || !stackPush(stack, PLATFORM, sizeof PLATFORM)) {
        return false;
    }
    uint64_t platformAt = stack->at;
    if (!stackPush(stack, info->random, sizeof info->random)) {
        return false;
    }
    const uint64_t pairs[AUXILIARY_PAIRS][2] = {
        {AT_SYSINFO_EHDR, info->vdso},
        {AT_MINSIGSTKSZ, info->signalStackMin},
        {AT_HWCAP, info->hardwareCaps},
        {AT_PAGESZ, ELF_PAGE},
        {AT_CLKTCK, USER_HZ},
        {AT_PHDR, info->programHeaders},
        {AT_PHENT, ELF_PROGRAM_HEADER_SIZE},
        {AT_PHNUM, info->programHeaderCount},
        {AT_BASE, info->interpreterBase},
        {AT_FLAGS, 0},
        {AT_ENTRY, info->entry},
        {AT_UID, info->uid},
        {AT_EUID, info->euid},
        {AT_GID, info->gid},
        {AT_EGID, info->egid},
        {AT_SECURE, info->secure},
        {AT_RANDOM, stack->at},
        {AT_HWCAP2, info->hardwareCaps2},
        {AT_EXECFN, fileNameAt},
        {AT_PLATFORM, platformAt},
        {AT_RSEQ_FEATURE_SIZE, RSEQ_FEATURE_SIZE},
        {AT_RSEQ_ALIGN, RSEQ_ALIGN},
        {AT_NULL, 0},
    };
    size_t skipped = info->vdso == 0 ? 1 : 0;
    uint64_t vectorSize = sizeof pairs - skipped * sizeof pairs[0];
    uint64_t argumentCount = info->argumentCount == 0 ? 1 : info->argumentCount;
    uint64_t words = 1 + argumentCount + 1 + info->environmentCount + 1;
    if (!stackDrop(stack, words * sizeof(uint64_t) + vectorSize)) {
        return false;
    }
    uint8_t *out = bytesAt(stack, stack->at);
    store64(out, argumentCount);
    uint64_t text = stringsAt;
    out = putPointers(stack, out + sizeof(uint64_t), &text, argumentCount);
    out = putPointers(stack, out, &text, info->environmentCount);
    memcpy(out, pairs[skipped], vectorSize);
    return true;
}

int elfBuildStack(const struct ElfStackInfo *info, uint8_t *buffer, size_t bufferSize, uint64_t stackTop,
                  uint64_t *stackPointer) {
    uint64_t size = 0;
    int error = elfStackMeasure(info, &size);
    if (error != 0) {
        return error;
    }
    struct StackBuild stack = {.buffer = buffer, .bottom = stackTop - bufferSize, .at = stackTop};
    uint64_t fileNameAt = 0;
    if (!pushStrings(&stack, info, &fileNameAt) || !pushTables(&stack, info, fileNameAt)) {
        return -E2BIG;
    }
    *stackPointer = stack.at;
    return 0;
}
