// A static Linux program checking what the kernel started it with, as Linux v6.12 starts one (docs/research/ELF.md):
// registers, flags, the stack's arguments, environment and auxiliary vector, its own memory. Built twice by Clang for
// Linux (the Makefile's programs), as a static program and as a static-pie, without a libc: no system call but
// exit_group, whose code is the number of the first check that failed, 0 when all passed. No pointer is stored in data,
// so the static-pie needs no relocations (on Linux its libc would apply them).
#include <stddef.h>
#include <stdint.h>

// The boot test's strings (src/init/user_tests.c's runElfPrograms).
static constexpr int ARGUMENT_COUNT = 3;
static constexpr int ENVIRONMENT_COUNT = 2;

// The auxiliary vector's keys in the order Linux v6.12 writes them on x86-64 (fs/binfmt_elf.c's create_elf_tables,
// ARCH_DLINFO): AT_SYSINFO_EHDR (tests/programs/vdso_check.c's), AT_MINSIGSTKSZ to AT_RSEQ_ALIGN.
static const uint64_t KEYS[] = {33, 51, 16, 6, 17, 3, 4, 5, 7, 8, 9, 11, 12, 13, 14, 23, 25, 26, 31, 15, 27, 28};
static constexpr size_t KEY_COUNT = sizeof KEYS / sizeof KEYS[0];

enum Key : uint64_t {
    AT_PHDR = 3,
    AT_PHENT = 4,
    AT_PHNUM = 5,
    AT_PAGESZ = 6,
    AT_BASE = 7,
    AT_FLAGS = 8,
    AT_ENTRY = 9,
    AT_UID = 11,
    AT_EUID = 12,
    AT_GID = 13,
    AT_EGID = 14,
    AT_PLATFORM = 15,
    AT_HWCAP = 16,
    AT_CLKTCK = 17,
    AT_SECURE = 23,
    AT_RANDOM = 25,
    AT_HWCAP2 = 26,
    AT_RSEQ_FEATURE_SIZE = 27,
    AT_RSEQ_ALIGN = 28,
    AT_EXECFN = 31,
    AT_MINSIGSTKSZ = 51,
};

// AT_HWCAP2's one bit today; whether it is right is arch_prctl_check.c's.
static constexpr uint64_t HWCAP2_FSGSBASE = 1u << 1;

// The ELF header the linker puts at the first loaded byte; its fields this program reads.
struct ElfHeader {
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
};
// Hidden: in this file, so reached relative to the code, never through a relocated table.
[[gnu::visibility("hidden")]] extern const struct ElfHeader __ehdr_start;
[[gnu::visibility("hidden")]] extern char _start[];

// Initialised data and a bss, each to be found as linked and to take writes.
static volatile uint64_t data = 0x0123456789abcdef;
static volatile uint64_t bss[1024];

static bool same(const char *left, const char *right) {
    while (*left != '\0' && *left == *right) {
        left++;
        right++;
    }
    return *left == *right;
}

static bool sameStrings(char *const *strings, const char *expected, int count) {
    for (int index = 0; index < count; index++) {
        if (!same(strings[index], expected)) {
            return false;
        }
        while (*expected != '\0') {
            expected++;
        }
        expected++;
    }
    return strings[count] == nullptr;
}

static uint64_t cpuidEdx(uint32_t leaf) {
    uint32_t eax = leaf;
    uint32_t ebx;
    uint32_t ecx = 0;
    uint32_t edx;
    __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx));
    return edx;
}

// The vector's pairs from vector, their keys in Linux's order, ending in AT_NULL.
static bool linuxsOrder(const uint64_t *vector) {
    for (size_t index = 0; index < KEY_COUNT; index++) {
        if (vector[2 * index] != KEYS[index]) {
            return false;
        }
    }
    return vector[2 * KEY_COUNT] == 0;
}

static uint64_t value(const uint64_t *vector, uint64_t key) {
    for (; vector[0] != 0; vector += 2) {
        if (vector[0] == key) {
            return vector[1];
        }
    }
    return UINT64_MAX;
}

static bool fixedValues(const uint64_t *vector) {
    return value(vector, AT_PAGESZ) == 4096 && value(vector, AT_CLKTCK) == 100 && value(vector, AT_PHENT) == 56 &&
           value(vector, AT_BASE) == 0 && value(vector, AT_FLAGS) == 0 && value(vector, AT_SECURE) == 0 &&
           value(vector, AT_UID) == 0 && value(vector, AT_EUID) == 0 && value(vector, AT_GID) == 0 &&
           value(vector, AT_EGID) == 0 && value(vector, AT_MINSIGSTKSZ) == 2048 &&
           value(vector, AT_RSEQ_FEATURE_SIZE) == 33 && value(vector, AT_RSEQ_ALIGN) == 64;
}

static bool randomBytes(const uint64_t *vector, const uint64_t *stack) {
    const uint64_t *bytes = (const uint64_t *)value(vector, AT_RANDOM);
    return bytes > stack && (bytes[0] | bytes[1]) != 0;
}

static bool memoryWorks(void) {
    if (data != 0x0123456789abcdef) {
        return false;
    }
    data = 42;
    for (size_t index = 0; index < sizeof bss / sizeof bss[0]; index++) {
        if (bss[index] != 0) {
            return false;
        }
        bss[index] = index;
    }
    return data == 42 && bss[1023] == 1023;
}

// Linux grows the stack at once by 128 KiB below what the exec put there: 100 KiB down takes a write.
static bool stackRoom(const uint64_t *stack) {
    volatile const char *low = (volatile const char *)stack - 100 * 1024;
    *(volatile char *)low = 1;
    return *low == 1;
}

int programCheck(uint64_t *stack, uint64_t registers, uint64_t flags) {
    char *const *arguments = (char *const *)(stack + 1);
    char *const *environment = arguments + stack[0] + 1;
    const uint64_t *vector = (const uint64_t *)(environment + ENVIRONMENT_COUNT + 1);
    const bool checks[] = {
        registers == 0,
        (flags & 0xfff) == 0x202,
        (uint64_t)stack % 16 == 0,
        stack[0] == ARGUMENT_COUNT,
        sameStrings(arguments + 1, "hello\0world", ARGUMENT_COUNT - 1),
        sameStrings(environment, "HOME=/\0TERM=linux", ENVIRONMENT_COUNT),
        linuxsOrder(vector),
        fixedValues(vector),
        value(vector, AT_PHDR) == (uint64_t)&__ehdr_start + __ehdr_start.programHeaders,
        value(vector, AT_PHNUM) == __ehdr_start.programHeaderCount,
        value(vector, AT_ENTRY) == (uint64_t)_start,
        value(vector, AT_HWCAP) == cpuidEdx(1) && (value(vector, AT_HWCAP2) & ~HWCAP2_FSGSBASE) == 0,
        same((const char *)value(vector, AT_EXECFN), arguments[0]),
        same((const char *)value(vector, AT_PLATFORM), "x86_64"),
        randomBytes(vector, stack),
        memoryWorks(),
        stackRoom(stack),
    };
    for (size_t index = 0; index < sizeof checks / sizeof checks[0]; index++) {
        if (!checks[index]) {
            return (int)index + 1;
        }
    }
    return 0;
}
