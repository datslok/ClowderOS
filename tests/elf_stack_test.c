#include "lib/bytes.h"
#include "lib/elf.h"
#include "lib/errno.h"
#include "test.h"

#include <stdint.h>

// A new program's initial stack, as Linux v6.12 builds it: fs/exec.c's do_execveat_common, copy_strings and
// bprm_stack_limits, fs/binfmt_elf.c's create_elf_tables, arch/x86's arch_align_stack and ARCH_DLINFO. The layouts
// below are traced by hand from them, T being the stack's top.

static constexpr uint64_t TOP = 0x7ffffffff000;
static constexpr size_t BUFFER = 256 * 1024;
static constexpr uint64_t MIB = 1024 * 1024;

static uint8_t stackBuffer[BUFFER];
static uint64_t stackPointer;
static struct ElfStackInfo info;

static const char *const ARGUMENTS[] = {"prog", "-v"};
static const char *const ENVIRONMENT[] = {"HOME=/"};
static const char *const WORDS[] = {"a", "bb", "ccc", "dddd", "eeeee"};

static void makeInfo(void) {
    info = (struct ElfStackInfo){
        .arguments = ARGUMENTS,
        .argumentCount = 2,
        .environment = ENVIRONMENT,
        .environmentCount = 1,
        .fileName = "/bin/prog",
        .entry = 0x401000,
        .programHeaders = 0x400040,
        .programHeaderCount = 4,
        .interpreterBase = 0,
        .hardwareCaps = 0x178bfbff,
        .hardwareCaps2 = 2,
        .signalStackMin = 0xd30,
        .uid = 1000,
        .euid = 1001,
        .gid = 1002,
        .egid = 1003,
        .secure = false,
        .shift = 0x123,
        .stackLimit = 8 * MIB,
    };
    for (size_t index = 0; index < sizeof info.random; index++) {
        info.random[index] = (uint8_t)(0xa0 + index);
    }
}

// Built into the last size bytes of the buffer, the rest stale, so a byte left unwritten shows.
static int build(size_t size) {
    memset(stackBuffer, 0xaa, sizeof stackBuffer);
    stackPointer = 0;
    return elfBuildStack(&info, stackBuffer + BUFFER - size, size, TOP, &stackPointer);
}

static uint8_t *at(uint64_t address) {
    return stackBuffer + BUFFER - (TOP - address);
}

static uint64_t word(uint64_t address) {
    return load64(at(address));
}

static bool zeroes(uint64_t from, uint64_t to) {
    for (uint64_t address = from; address < to; address++) {
        if (*at(address) != 0) {
            return false;
        }
    }
    return true;
}

TEST(aStacksLayoutIsLinuxs) {
    makeInfo();
    REQUIRE_EQUAL(build(4096), 0);
    // Strings at T - 33 up: "prog", "-v", "HOME=/", "/bin/prog", 8 zeroes. T - 33 - 0x123 rounded down to 16 is
    // T - 0x150; "x86_64" at T - 0x157, the random bytes at T - 0x167; 22 auxiliary pairs (0x160 bytes) and 6
    // words below them, rounded down to 16: T - 0x300.
    CHECK_EQUAL(stackPointer, TOP - 0x300);
    CHECK(memcmp(at(TOP - 33), "prog\0-v\0HOME=/\0/bin/prog\0\0\0\0\0\0\0\0\0", 33) == 0);
    CHECK(zeroes(TOP - 0x150, TOP - 33));
    CHECK(memcmp(at(TOP - 0x157), "x86_64", 7) == 0);
    CHECK(memcmp(at(TOP - 0x167), info.random, 16) == 0);
    CHECK(zeroes(TOP - 0x170, TOP - 0x167));

    const uint64_t words[] = {2, TOP - 33, TOP - 28, 0, TOP - 25, 0};
    for (size_t index = 0; index < 6; index++) {
        CHECK_EQUAL(word(TOP - 0x300 + 8 * index), words[index]);
    }
    const uint64_t pairs[][2] = {
        {AT_MINSIGSTKSZ, 0xd30},
        {AT_HWCAP, 0x178bfbff},
        {AT_PAGESZ, 4096},
        {AT_CLKTCK, 100},
        {AT_PHDR, 0x400040},
        {AT_PHENT, 56},
        {AT_PHNUM, 4},
        {AT_BASE, 0},
        {AT_FLAGS, 0},
        {AT_ENTRY, 0x401000},
        {AT_UID, 1000},
        {AT_EUID, 1001},
        {AT_GID, 1002},
        {AT_EGID, 1003},
        {AT_SECURE, 0},
        {AT_RANDOM, TOP - 0x167},
        {AT_HWCAP2, 2},
        {AT_EXECFN, TOP - 18},
        {AT_PLATFORM, TOP - 0x157},
        {AT_RSEQ_FEATURE_SIZE, 33},
        {AT_RSEQ_ALIGN, 64},
        {AT_NULL, 0},
    };
    for (size_t index = 0; index < 22; index++) {
        CHECK_EQUAL(word(TOP - 0x2d0 + 16 * index), pairs[index][0]);
        CHECK_EQUAL(word(TOP - 0x2c8 + 16 * index), pairs[index][1]);
    }
}

// The most it can take: 8 + 25 bytes of strings + the shift 0x123 + 15 to align + 7 + 16 + 15 to align + 6 words
// + 368 bytes of vector = 793, of which 0x300 (768) are used, as there is no vDSO; a buffer of the measure is enough.
TEST(theMeasureBoundsTheStack) {
    makeInfo();
    uint64_t size = 0;
    REQUIRE_EQUAL(elfStackMeasure(&info, &size), 0);
    CHECK_EQUAL(size, 793u);
    CHECK_EQUAL(build(size), 0);
    CHECK_EQUAL(stackPointer, TOP - 0x300);
}

TEST(aSecureProgramIsTold) {
    makeInfo();
    info.secure = true;
    REQUIRE_EQUAL(build(4096), 0);
    CHECK_EQUAL(word(TOP - 0x2d0 + 16 * 14), AT_SECURE);
    CHECK_EQUAL(word(TOP - 0x2c8 + 16 * 14), 1u);
}

TEST(noArgumentsGiveAnEmptyArgv0) {
    makeInfo();
    info.arguments = nullptr;
    info.argumentCount = 0;
    REQUIRE_EQUAL(build(4096), 0);
    // "" at T - 26 (0x1a) below "HOME=/"; T - 0x13d after the shift, rounded to T - 0x140; "x86_64" and the random
    // bytes to T - 0x157, the vector to T - 0x2b7, 5 words to T - 0x2df, rounded to T - 0x2e0.
    CHECK_EQUAL(stackPointer, TOP - 0x2e0);
    CHECK_EQUAL(word(TOP - 0x2e0), 1u);
    CHECK_EQUAL(word(TOP - 0x2d8), TOP - 26);
    CHECK_EQUAL(*at(TOP - 26), 0u);
    CHECK_EQUAL(word(TOP - 0x2d0), 0u);
    CHECK_EQUAL(word(TOP - 0x2c8), TOP - 25);
    CHECK_EQUAL(word(TOP - 0x2c0), 0u);
    CHECK_EQUAL(word(TOP - 0x2b8), AT_MINSIGSTKSZ);
}

// argc, argv and envp read back as a program's start-up code reads them.
static void checkStrings(size_t argumentCount, size_t environmentCount) {
    CHECK_EQUAL(stackPointer % 16, 0u);
    CHECK_EQUAL(word(stackPointer), argumentCount);
    uint64_t next = stackPointer + 8;
    for (size_t index = 0; index < argumentCount; index++, next += 8) {
        CHECK_EQUAL((const char *)at(word(next)), WORDS[index]);
    }
    CHECK_EQUAL(word(next), 0u);
    next += 8;
    for (size_t index = 0; index < environmentCount; index++, next += 8) {
        CHECK_EQUAL((const char *)at(word(next)), WORDS[index]);
    }
    CHECK_EQUAL(word(next), 0u);
    CHECK_EQUAL(word(next + 8), AT_MINSIGSTKSZ);
    CHECK_EQUAL(word(next + 8 + 16 * 15), AT_RANDOM);
    CHECK(memcmp(at(word(next + 16 + 16 * 15)), info.random, 16) == 0);
    CHECK_EQUAL(word(next + 8 + 16 * 21), AT_NULL);
}

TEST(theStackIsAlignedForEveryCountAndShift) {
    const uint32_t shifts[] = {0, 1, 8, 15, ELF_STACK_SHIFT_MAX - 1};
    for (size_t arguments = 1; arguments <= 5; arguments++) {
        for (size_t environment = 0; environment <= 5; environment++) {
            for (size_t index = 0; index < 5; index++) {
                makeInfo();
                info.arguments = WORDS;
                info.argumentCount = arguments;
                info.environment = WORDS;
                info.environmentCount = environment;
                info.shift = shifts[index];
                uint64_t size = 0;
                REQUIRE_EQUAL(elfStackMeasure(&info, &size), 0);
                REQUIRE_EQUAL(build(size), 0);
                checkStrings(arguments, environment);
            }
        }
    }
}

TEST(theArgumentSpaceIsAQuarterOfTheStackLimitWithinItsBounds) {
    CHECK_EQUAL(elfArgumentSpace(8 * MIB), 2 * MIB);
    CHECK_EQUAL(elfArgumentSpace(64 * MIB), 6 * MIB);
    CHECK_EQUAL(elfArgumentSpace(UINT64_MAX), 6 * MIB);
    CHECK_EQUAL(elfArgumentSpace(256 * 1024), 128 * 1024u);
    CHECK_EQUAL(elfArgumentSpace(0), 128 * 1024u);
}

static char longText[ELF_STRING_MAX + 1];

static const char *textOf(size_t length) {
    memset(longText, 'x', length);
    longText[length] = '\0';
    return longText;
}

// Linux's valid_arg_len: a string with its '\0' at most MAX_ARG_STRLEN, wherever it is.
TEST(aStringOverTheMostIsTooBig) {
    makeInfo();
    const char *arguments[] = {"prog", nullptr};
    info.arguments = arguments;
    arguments[1] = textOf(ELF_STRING_MAX - 1);
    CHECK_EQUAL(build(BUFFER), 0);
    arguments[1] = textOf(ELF_STRING_MAX);
    CHECK_EQUAL(build(BUFFER), -E2BIG);

    makeInfo();
    const char *environment[] = {nullptr};
    info.environment = environment;
    environment[0] = textOf(ELF_STRING_MAX - 1);
    CHECK_EQUAL(build(BUFFER), 0);
    environment[0] = textOf(ELF_STRING_MAX);
    CHECK_EQUAL(build(BUFFER), -E2BIG);

    makeInfo();
    info.fileName = textOf(ELF_STRING_MAX - 1);
    CHECK_EQUAL(build(BUFFER), 0);
    info.fileName = textOf(ELF_STRING_MAX);
    CHECK_EQUAL(build(BUFFER), -E2BIG);
}

// A file name of length fits under a 128 KiB space; one byte more does not.
static void checkSpaceEdge(size_t length) {
    info.fileName = textOf(length);
    CHECK_EQUAL(build(BUFFER), 0);
    info.fileName = textOf(length + 1);
    CHECK_EQUAL(build(BUFFER), -E2BIG);
}

// bprm_stack_limits: the strings, the file name's and an added empty argv[0] included, and 8 bytes a pointer.
TEST(stringsAndPointersOverTheSpaceAreTooBig) {
    makeInfo();
    info.stackLimit = 0;
    info.arguments = WORDS;
    info.argumentCount = 1;
    info.environmentCount = 0;
    // 131072 = 8 (one pointer) + 2 ("a") + length + 1.
    checkSpaceEdge(131061);

    info.argumentCount = 0;
    // 131072 = 8 (the added argv[0]'s pointer) + 1 (its "") + length + 1.
    checkSpaceEdge(131062);

    static const char *environment[1000];
    for (size_t index = 0; index < 1000; index++) {
        environment[index] = "e";
    }
    info.argumentCount = 1;
    info.environment = environment;
    info.environmentCount = 1000;
    // 131072 = 8008 (1001 pointers) + 2000 ("e"s) + 2 ("a") + length + 1.
    checkSpaceEdge(121061);
}

// Counts are checked before any string is read; 2^61 pointers of 8 bytes would wrap to none.
TEST(tooManyStringsAreTooBigBeforeAnyIsRead) {
    const size_t counts[] = {ELF_STRINGS_MAX + 1, (size_t)1 << 61, ((size_t)1 << 61) + 1};
    for (size_t index = 0; index < 3; index++) {
        makeInfo();
        info.argumentCount = counts[index];
        CHECK_EQUAL(build(BUFFER), -E2BIG);
        makeInfo();
        info.environmentCount = counts[index];
        CHECK_EQUAL(build(BUFFER), -E2BIG);
    }
}

TEST(aStackOnlyFitsAWholeBuffer) {
    makeInfo();
    for (size_t size = 0; size < 0x300; size++) {
        CHECK_EQUAL(build(size), -E2BIG);
    }
    CHECK_EQUAL(build(0x300), 0);
    CHECK_EQUAL(stackPointer, TOP - 0x300);
}
