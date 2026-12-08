#include "address_space_helpers.h"
#include "arch/paging.h"
#include "elf_program_helpers.h"
#include "lib/bytes.h"
#include "lib/errno.h"
#include "proc/exec.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

// A program file loaded into a new space as Linux v6.12's load_elf_binary maps it (fs/binfmt_elf.c: elf_map,
// elf_load, padzero; fs/exec.c: setup_arg_pages), on fake pages. The made-up program: tests/elf_program_helpers.h.

static constexpr uint64_t TOP = 0x7ffffffff000;
static constexpr uint64_t MIB = 1ull << 20;
static constexpr uint64_t PRESENT = PAGE_USER | PAGE_PRESENT | PAGE_ACCESSED | PAGE_DIRTY;

static const char *const ARGUMENTS[] = {"prog", "-v"};
static const char *const ENVIRONMENT[] = {"HOME=/"};

static uint64_t randomWord;
static size_t buffersOut;
static bool buffersFail;
static struct ExecContext context;
static struct ExecArguments arguments;
static struct ExecImage image;

static void fillRandom(void *unused, uint64_t words[EXEC_RANDOM_WORDS]) {
    (void)unused;
    for (size_t index = 0; index < EXEC_RANDOM_WORDS; index++) {
        words[index] = randomWord + index;
    }
}

static void *allocate(void *unused, size_t size) {
    (void)unused;
    if (buffersFail) {
        return nullptr;
    }
    buffersOut++;
    return malloc(size);
}

static void release(void *unused, void *buffer, size_t size) {
    (void)unused;
    (void)size;
    buffersOut--;
    free(buffer);
}

// Linux's norandmaps unless a test turns it on; the made-up program; the stack test's strings.
static void prepare(size_t pages) {
    fakeSpacesStart(pages);
    programMake();
    randomWord = 0x0123456789abcdef;
    buffersOut = 0;
    buffersFail = false;
    context = (struct ExecContext){
        .memory = &fakeSpaces.memory,
        .random = fillRandom,
        .allocate = allocate,
        .free = release,
        .randomize = false,
        .hardwareCaps = 0x178bfbff,
        .hardwareCaps2 = 2,
        .signalStackMin = 2048,
        .uid = 1000,
        .gid = 1002,
    };
    arguments = (struct ExecArguments){
        .arguments = ARGUMENTS,
        .argumentCount = 2,
        .environment = ENVIRONMENT,
        .environmentCount = 1,
        .fileName = "/bin/prog",
        .stackLimit = 8 * MIB,
    };
    image = (struct ExecImage){};
}

static int load(void) {
    return execLoad(&context, programFile, PROGRAM_FILE_SIZE, &arguments, &image);
}

static uint64_t userWord(uint64_t address) {
    return load64(fakeSpaceByte(image.space, address));
}

static bool mapped(uint64_t address) {
    struct PageTranslation translation = {};
    return pageTableTranslate(&fakeSpaces.tables, image.space->root, address, &translation) == 0;
}

// Whether the user bytes at address match the file's from offset.
static bool sameAsFile(uint64_t address, uint64_t offset, uint64_t size) {
    for (uint64_t index = 0; index < size; index++) {
        if (*fakeSpaceByte(image.space, address + index) != programFile[offset + index]) {
            return false;
        }
    }
    return true;
}

static bool zeroes(uint64_t address, uint64_t size) {
    for (uint64_t index = 0; index < size; index++) {
        if (*fakeSpaceByte(image.space, address + index) != 0) {
            return false;
        }
    }
    return true;
}

// The region find_vma gives for address in the loaded space.
static void checkRegion(uint64_t address, uint64_t start, uint64_t end, enum RegionFlags flags) {
    const struct Region *region = addressSpaceFindRegion(image.space, address);
    REQUIRE(region != nullptr);
    CHECK_EQUAL(region->start, start);
    CHECK_EQUAL(region->end, end);
    CHECK_EQUAL((uint64_t)region->flags, (uint64_t)flags);
}

// The pages holding each segment's file bytes, with its rights; a page holds the file's bytes around the segment's,
// as Linux maps whole pages of the file, except past a file part followed by a bss, which padzero clears. The bss's
// pages past them come on first touch (mm/address_space.h's addressSpaceFault).
TEST(aStaticProgramIsMappedAsLinuxMapsIt) {
    prepare(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(load(), 0);
    CHECK_EQUAL(image.entry, PROGRAM_ENTRY);
    CHECK_EQUAL(fakeSpaceTranslate(image.space, 0x400000).flags, PAGE_NO_EXECUTE | PRESENT);
    CHECK(sameAsFile(0x400000, 0, 0x1000));
    CHECK_EQUAL(fakeSpaceTranslate(image.space, 0x401000).flags, PRESENT);
    CHECK(sameAsFile(0x401000, 0x1000, 0x1000));
    CHECK_EQUAL(fakeSpaceTranslate(image.space, 0x402000).flags, PAGE_WRITE | PAGE_NO_EXECUTE | PRESENT);
    CHECK(sameAsFile(0x402000, 0x2000, 0x100));
    CHECK(zeroes(0x402100, 0xf00));
    CHECK(!mapped(0x403000));
    CHECK(!mapped(0x405000));
    CHECK(!mapped(0x406000));
    CHECK(!mapped(0x3ff000));
    CHECK_EQUAL(buffersOut, 0u);
    // A region each, its pages whole, with the segment's rights as Linux's VM_READ, VM_WRITE and VM_EXEC.
    checkRegion(0x3ff000, 0x400000, 0x401000, REGION_READ);
    checkRegion(0x400fff, 0x400000, 0x401000, REGION_READ);
    checkRegion(0x401000, 0x401000, 0x402000, REGION_READ | REGION_EXEC);
    checkRegion(0x402000, 0x402000, 0x406000, REGION_READ | REGION_WRITE | REGION_ACCOUNT);
}

// Linux's places with norandmaps; the space keeps mmap's base and the break for brk and mmap.
TEST(theSpaceKeepsTheLayout) {
    prepare(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(load(), 0);
    CHECK_EQUAL(image.layout.stackTop, TOP);
    CHECK_EQUAL(image.space->mmapBase, 0x7ffff7fff000u);
    CHECK_EQUAL(image.space->mmapLegacyBase, 0x2aaaaaaab000u);
    CHECK(!image.space->randomize);
    CHECK_EQUAL(image.space->startBrk, 0x406000u);
    CHECK_EQUAL(image.space->brk, 0x406000u);
}

// The stack as elfBuildStack lays it out from the stack top (traced in tests/elf_stack_test.c's terms: strings to
// T - 33, rounded to T - 0x30, "x86_64" and the random bytes to T - 0x47, the vector to T - 0x1a7, 6 words to
// T - 0x1d7, rounded to T - 0x1e0); its region 128 KiB below its last page, as setup_arg_pages grows it, only that
// page mapped, the rest and the growth to the limit left to faults.
TEST(itsStackIsBuiltAndMapped) {
    prepare(FAKE_PHYSICAL_PAGES);
    REQUIRE_EQUAL(load(), 0);
    CHECK_EQUAL(image.stackPointer, TOP - 0x1e0);
    CHECK_EQUAL(userWord(TOP - 0x1e0), 2u);
    CHECK_EQUAL((const char *)fakeSpaceByte(image.space, userWord(TOP - 0x1d8)), "prog");
    CHECK_EQUAL((const char *)fakeSpaceByte(image.space, userWord(TOP - 0x1c0)), "HOME=/");
    const uint64_t vector = TOP - 0x1b0;
    const uint64_t pairs[][2] = {
        {0, AT_MINSIGSTKSZ}, {1, AT_HWCAP}, {4, AT_PHDR},  {6, AT_PHNUM},
        {9, AT_ENTRY},       {10, AT_UID},  {13, AT_EGID}, {16, AT_HWCAP2},
    };
    const uint64_t values[] = {2048, 0x178bfbff, 0x400040, 4, PROGRAM_ENTRY, 1000, 1002, 2};
    for (size_t index = 0; index < sizeof values / sizeof values[0]; index++) {
        CHECK_EQUAL(userWord(vector + 16 * pairs[index][0]), pairs[index][1]);
        CHECK_EQUAL(userWord(vector + 16 * pairs[index][0] + 8), values[index]);
    }
    CHECK_EQUAL(userWord(vector + 16 * 15), AT_RANDOM);
    CHECK_EQUAL(userWord(vector + 16 * 15 + 8), TOP - 0x47);
    CHECK_EQUAL(userWord(TOP - 0x47), randomWord + EXEC_RANDOM_BYTES);
    CHECK_EQUAL(userWord(TOP - 0x3f), randomWord + EXEC_RANDOM_BYTES + 1);
    CHECK_EQUAL(fakeSpaceTranslate(image.space, TOP - PAGE_SIZE).flags, PAGE_WRITE | PAGE_NO_EXECUTE | PRESENT);
    CHECK(!mapped(TOP - 2 * PAGE_SIZE));
    CHECK(!mapped(TOP - 0x21000));
    // One region over it, growing down as Linux's VM_STACK_FLAGS; nothing above.
    checkRegion(0x406000, TOP - 0x21000, TOP, REGION_READ | REGION_WRITE | REGION_GROWS_DOWN | REGION_ACCOUNT);
    CHECK(addressSpaceFindRegion(image.space, TOP) == nullptr);
}

// The stack's 33 pages, then 6 of segments, 4 of them data. Refused as get_arg_page's growth, setup_arg_pages' and
// elf_load's mappings are.
TEST(aLoadKeepsToTheRunningProcesssLimits) {
    static const struct {
        enum LimitedResource resource;
        uint64_t pages;
        int error;
    } CASES[] = {{RLIMIT_AS, 0, -E2BIG},   {RLIMIT_AS, 32, -EFAULT},  {RLIMIT_AS, 33, -ENOMEM},
                 {RLIMIT_AS, 38, -ENOMEM}, {RLIMIT_DATA, 3, -ENOMEM}, {RLIMIT_AS, 39, 0},
                 {RLIMIT_DATA, 4, 0}};
    for (size_t index = 0; index < sizeof CASES / sizeof CASES[0]; index++) {
        prepare(FAKE_PHYSICAL_PAGES);
        fakeSpaces.limits[CASES[index].resource].soft = CASES[index].pages * PAGE_SIZE;
        CHECK_EQUAL(load(), CASES[index].error);
        CHECK_EQUAL(buffersOut, (size_t)0);
        if (CASES[index].error == 0) {
            CHECK_EQUAL(image.space->pageCounts.mapped, 39u);
            CHECK_EQUAL(image.space->pageCounts.data, 4u);
            CHECK_EQUAL(image.space->startData, 0x402010u);
            CHECK_EQUAL(image.space->endData, 0x402100u);
            addressSpacePut(image.space);
        }
        CHECK_EQUAL(fakePhysicalHeld(&fakeSpaces.physical), FAKE_SPACE_KERNEL_PAGES);
    }
}

// PT_GNU_STACK asking for an executable stack gets one, as Linux's EXSTACK_ENABLE_X.
TEST(anExecutableStackIsMappedSo) {
    prepare(FAKE_PHYSICAL_PAGES);
    programPutHeader(3, PT_GNU_STACK, PF_R | PF_W | PF_X, 0, 0, 0, 0, 16);
    REQUIRE_EQUAL(load(), 0);
    CHECK_EQUAL(fakeSpaceTranslate(image.space, TOP - PAGE_SIZE).flags, PAGE_WRITE | PRESENT);
    checkRegion(TOP - 1, TOP - 0x21000, TOP,
                REGION_READ | REGION_WRITE | REGION_EXEC | REGION_GROWS_DOWN | REGION_ACCOUNT);
}

// A bss where the file goes on past the segment's file part: zero from there, as padzero clears the page's rest.
TEST(aBssIsZeroWhereTheFileGoesOn) {
    prepare(FAKE_PHYSICAL_PAGES);
    programPutHeader(2, PT_LOAD, PF_R | PF_W, 0x2010, 0x402010, 0x80, 0x3000, 0x1000);
    REQUIRE_EQUAL(load(), 0);
    CHECK(sameAsFile(0x402000, 0x2000, 0x90));
    CHECK(zeroes(0x402090, 0xf70));
}

// A segment ending with the file, mid-page, no bss: its page holds the file's bytes up to the file's end, then zeroes
// (Linux would raise SIGBUS there).
TEST(nothingPastTheFilesEndIsCopied) {
    prepare(FAKE_PHYSICAL_PAGES);
    programPutHeader(2, PT_LOAD, PF_R | PF_W, 0x2010, 0x402010, 0xf0, 0xf0, 0x1000);
    REQUIRE_EQUAL(load(), 0);
    CHECK(sameAsFile(0x402000, 0x2000, 0x100));
    CHECK(zeroes(0x402100, 0xf00));
}

// A segment with no rights is Linux's PROT_NONE mapping: touching it faults, so ours maps nothing there, but its
// region is kept, as Linux's VMA, so nothing else is placed over it.
TEST(aSegmentWithoutRightsIsNotMapped) {
    prepare(FAKE_PHYSICAL_PAGES);
    programPutHeader(0, PT_LOAD, 0, 0, 0x400000, 0x200, 0x200, 0x1000);
    REQUIRE_EQUAL(load(), 0);
    CHECK(!mapped(0x400000));
    CHECK(mapped(0x401000));
    checkRegion(0x400000, 0x400000, 0x401000, (enum RegionFlags)0);
}

// A static-pie moved below mmap's base (0x7ffff7fff000 less its 0x6000 span): its entry, AT_PHDR and AT_ENTRY with it.
TEST(aStaticPieIsLoadedAtItsBias) {
    prepare(FAKE_PHYSICAL_PAGES);
    store16(programFile + 16, ET_DYN);
    store64(programFile + 24, 0x1000);
    programPutHeader(0, PT_LOAD, PF_R, 0, 0, 0x200, 0x200, 0x1000);
    programPutHeader(1, PT_LOAD, PF_R | PF_X, 0x1000, 0x1000, 0x80, 0x80, 0x1000);
    programPutHeader(2, PT_LOAD, PF_R | PF_W, 0x2010, 0x2010, 0xf0, 0x3000, 0x1000);
    REQUIRE_EQUAL(load(), 0);
    const uint64_t bias = 0x7ffff7ff9000;
    CHECK_EQUAL(image.layout.bias, bias);
    CHECK_EQUAL(image.entry, bias + 0x1000);
    CHECK(sameAsFile(bias + 0x1000, 0x1000, 0x80));
    CHECK(zeroes(bias + 0x2100, 0xf00));
    CHECK(!mapped(bias + 0x3000));
    CHECK_EQUAL(userWord(TOP - 0x1b0 + 16 * 4 + 8), bias + 0x40);
    CHECK_EQUAL(userWord(TOP - 0x1b0 + 16 * 9 + 8), bias + 0x1000);
}

// With randomization the layout is execPickLayout's from the same words, and the tables move by their shift.
TEST(aRandomizedLoadUsesItsWords) {
    prepare(FAKE_PHYSICAL_PAGES);
    context.randomize = true;
    REQUIRE_EQUAL(load(), 0);
    uint64_t words[EXEC_RANDOM_WORDS];
    fillRandom(nullptr, words);
    struct ExecLayout expected = {};
    struct ElfHeader header = {};
    struct ElfProgram program = {};
    REQUIRE_EQUAL(elfCheckHeader(programFile, PROGRAM_FILE_SIZE, &header), 0);
    REQUIRE_EQUAL(
        elfCheckSegments(&header, programFile + header.programHeadersAt, PROGRAM_FILE_SIZE, USER_SPACE_END, &program),
        0);
    REQUIRE_EQUAL(execPickLayout(&program, 8 * MIB, true, words, &expected), 0);
    CHECK_EQUAL(image.layout.stackTop, expected.stackTop);
    CHECK_EQUAL(image.space->mmapBase, expected.mmapBase);
    CHECK_EQUAL(image.space->mmapLegacyBase, expected.mmapLegacyBase);
    CHECK(image.space->randomize);
    CHECK_EQUAL(image.space->brk, expected.brk);
    // The strings end 33 bytes below the top; the shift's word modulo 8 KiB moves the rest down.
    uint64_t shifted = (expected.stackTop - 33 - words[EXEC_RANDOM_TABLES] % ELF_STACK_SHIFT_MAX) & ~15ull;
    CHECK_EQUAL(userWord(shifted - 7 - 16), words[EXEC_RANDOM_BYTES]);
}

// Linux's map_vdso: where mmap would put it, its data right below its code, both mapped from the kernel's pages;
// AT_SYSINFO_EHDR first in the vector, the code's address. A limit already reached does not refuse it.
TEST(theVdsoIsMappedAndTold) {
    prepare(FAKE_PHYSICAL_PAGES);
    uint64_t pages[2];
    REQUIRE_EQUAL(fakeSpaces.tables.allocate(fakeSpaces.tables.context, &pages[0]), 0);
    REQUIRE_EQUAL(fakeSpaces.tables.allocate(fakeSpaces.tables.context, &pages[1]), 0);
    fakeSpaces.memory.kernelImage = (struct PhysicalRange){.base = pages[0], .size = 2 * PAGE_SIZE};
    const struct ExecVdso vdso = {
        .data = {.physical = pages[0], .size = PAGE_SIZE, .flags = REGION_READ, .mayHave = REGION_READ},
        .code = {.physical = pages[1], .size = PAGE_SIZE, .flags = REGION_READ | REGION_EXEC, .mayHave = REGION_ACCESS},
    };
    context.vdso = &vdso;
    fakeSpaces.limits[RLIMIT_AS].soft = 39 * PAGE_SIZE;
    REQUIRE_EQUAL(load(), 0);
    const uint64_t codeAt = 0x7ffff7fff000 - PAGE_SIZE;
    CHECK_EQUAL(fakeSpaceTranslate(image.space, codeAt).physical, pages[1]);
    CHECK_EQUAL(fakeSpaceTranslate(image.space, codeAt - PAGE_SIZE).physical, pages[0]);
    checkRegion(codeAt, codeAt, codeAt + PAGE_SIZE, REGION_READ | REGION_EXEC | REGION_DONT_EXPAND);
    checkRegion(codeAt - 1, codeAt - PAGE_SIZE, codeAt, REGION_READ | REGION_DONT_EXPAND);
    const uint64_t vector = image.stackPointer + 6 * sizeof(uint64_t);
    CHECK_EQUAL(userWord(vector), AT_SYSINFO_EHDR);
    CHECK_EQUAL(userWord(vector + 8), codeAt);
    CHECK_EQUAL(userWord(vector + 16), AT_MINSIGSTKSZ);
    CHECK_EQUAL(userWord(vector + 22 * 16), AT_NULL);
    addressSpacePut(image.space);
    CHECK_EQUAL(fakePhysicalHeld(&fakeSpaces.physical), FAKE_SPACE_KERNEL_PAGES + 2);
}

// Each refusal leaves nothing: no space, no page, no buffer.
static void checkNothingLeft(void) {
    CHECK_EQUAL(fakeSpaces.freed, fakeSpaces.made);
    CHECK_EQUAL(fakeSpaces.regionsFreed, fakeSpaces.regionsMade);
    CHECK_EQUAL(fakeSpaces.physical.used - fakeSpaces.physical.freedCount, FAKE_SPACE_KERNEL_PAGES);
    CHECK_EQUAL(buffersOut, 0u);
    CHECK(image.space == nullptr);
}

TEST(aBadFileIsRefusedAsTheChecksSay) {
    prepare(FAKE_PHYSICAL_PAGES);
    programFile[0] = 0;
    CHECK_EQUAL(load(), -ENOEXEC);
    checkNothingLeft();
    prepare(FAKE_PHYSICAL_PAGES);
    programPutHeader(2, PT_LOAD, PF_R | PF_W, 0x2010, 0x402010, 0x3000, 0x100, 0x1000);
    CHECK_EQUAL(load(), -EINVAL);
    checkNothingLeft();
}

TEST(stringsOverTheLimitAreTooBig) {
    prepare(FAKE_PHYSICAL_PAGES);
    static char name[ELF_STRING_MAX + 1];
    memset(name, 'x', ELF_STRING_MAX);
    arguments.fileName = name;
    CHECK_EQUAL(load(), -E2BIG);
    checkNothingLeft();
}

// A segment on the stack's pages: Linux's MAP_FIXED_NOREPLACE refuses it, as the stack is mapped first.
TEST(aSegmentOverTheStackIsEexist) {
    prepare(FAKE_PHYSICAL_PAGES);
    programPutHeader(2, PT_LOAD, PF_R | PF_W, 0x2000, TOP - 0x2000, 0x100, 0x100, 0x1000);
    CHECK_EQUAL(load(), -EEXIST);
    checkNothingLeft();
}

TEST(runningOutOfMemoryIsEnomem) {
    // Every count of pages short of what the load takes.
    size_t pages = FAKE_SPACE_KERNEL_PAGES;
    for (;; pages++) {
        prepare(pages);
        int error = load();
        if (error == 0) {
            break;
        }
        CHECK_EQUAL(error, -ENOMEM);
        checkNothingLeft();
    }
    // The root, 3 tables for the program and 3 for the stack, a page each for 3 segments and the stack's.
    CHECK_EQUAL(pages, FAKE_SPACE_KERNEL_PAGES + 11);
    prepare(FAKE_PHYSICAL_PAGES);
    buffersFail = true;
    CHECK_EQUAL(load(), -ENOMEM);
    checkNothingLeft();
    // No record for the stack's region, then none for each segment's in turn: 4 regions.
    for (size_t records = 0; records < 4; records++) {
        prepare(FAKE_PHYSICAL_PAGES);
        fakeSpaces.regionsMost = records;
        CHECK_EQUAL(load(), -ENOMEM);
        checkNothingLeft();
    }
}
