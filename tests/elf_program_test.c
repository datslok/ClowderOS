#include "lib/bytes.h"
#include "lib/elf.h"
#include "lib/errno.h"
#include "test.h"

#include <stdint.h>

// A program's headers checked as untrusted input into a plan for loading, Linux's errors as fs/binfmt_elf.c's
// load_elf_binary and load_elf_phdrs (v6.12) give them, where we are stricter as docs/research/ELF.md says.

static constexpr uint64_t USER_END = 0x7ffffffff000;
static constexpr uint32_t PT_LOAD = 1;
static constexpr uint32_t PT_INTERP = 3;
static constexpr uint32_t PT_GNU_STACK = 0x6474e551;
static constexpr uint64_t FILE_SIZE = 0x2100;
static constexpr uint64_t ENTRY = 0x401000;

// A static program as linkers lay one out: its headers in the first, read-only segment, then code, then data with
// a bss, then the stack's rights.
static uint8_t file[4096];

static void putHeader(size_t index, uint32_t type, uint32_t flags, uint64_t offset, uint64_t address, uint64_t fileSize,
                      uint64_t memorySize, uint64_t align) {
    uint8_t *at = file + ELF_HEADER_SIZE + index * ELF_PROGRAM_HEADER_SIZE;
    store32(at, type);
    store32(at + 4, flags);
    store64(at + 8, offset);
    store64(at + 16, address);
    store64(at + 24, address);
    store64(at + 32, fileSize);
    store64(at + 40, memorySize);
    store64(at + 48, align);
}

static void setCount(size_t count) {
    store16(file + 56, (uint16_t)count);
}

static void makeProgram(void) {
    memset(file, 0, sizeof file);
    memcpy(file, "\x7f" "ELF", 4);
    file[4] = 2;
    file[5] = 1;
    file[6] = 1;
    store16(file + 16, ET_EXEC);
    store16(file + 18, 62);
    store32(file + 20, 1);
    store64(file + 24, ENTRY);
    store64(file + 32, ELF_HEADER_SIZE);
    store16(file + 52, ELF_HEADER_SIZE);
    store16(file + 54, ELF_PROGRAM_HEADER_SIZE);
    putHeader(0, PT_LOAD, PF_R, 0, 0x400000, 0x200, 0x200, 0x1000);
    putHeader(1, PT_LOAD, PF_R | PF_X, 0x1000, 0x401000, 0x80, 0x80, 0x1000);
    putHeader(2, PT_LOAD, PF_R | PF_W, 0x2010, 0x402010, 0xf0, 0x3000, 0x1000);
    putHeader(3, PT_GNU_STACK, PF_R | PF_W, 0, 0, 0, 0, 16);
    setCount(4);
}

static struct ElfHeader header;
static struct ElfProgram program;

static int checkHeader(uint64_t fileSize) {
    header = (struct ElfHeader){};
    return elfCheckHeader(file, fileSize, &header);
}

// Both steps, as the loader takes them.
static int check(void) {
    int error = checkHeader(FILE_SIZE);
    if (error != 0) {
        return error;
    }
    program = (struct ElfProgram){};
    return elfCheckSegments(&header, file + header.programHeadersAt, FILE_SIZE, USER_END, &program);
}

TEST(aStaticProgramsHeaderIsRead) {
    makeProgram();
    REQUIRE_EQUAL(checkHeader(FILE_SIZE), 0);
    CHECK_EQUAL(header.type, ET_EXEC);
    CHECK_EQUAL(header.entry, ENTRY);
    CHECK_EQUAL(header.programHeadersAt, ELF_HEADER_SIZE);
    CHECK_EQUAL(header.programHeaderCount, 4u);
}

TEST(aStaticProgramIsPlanned) {
    makeProgram();
    REQUIRE_EQUAL(check(), 0);
    CHECK_EQUAL(program.type, ET_EXEC);
    CHECK_EQUAL(program.entry, ENTRY);
    CHECK_EQUAL(program.programHeaderCount, 4u);
    CHECK_EQUAL(program.executableStack, false);
    CHECK_EQUAL(program.alignment, 0x1000u);
    REQUIRE_EQUAL(program.segmentCount, 3u);
    const struct ElfSegment *data = &program.segments[2];
    CHECK_EQUAL(data->address, 0x402010u);
    CHECK_EQUAL(data->fileOffset, 0x2010u);
    CHECK_EQUAL(data->fileSize, 0xf0u);
    CHECK_EQUAL(data->memorySize, 0x3000u);
    CHECK_EQUAL(data->flags, PF_R | PF_W);
    CHECK_EQUAL(program.segments[1].flags, PF_R | PF_X);
}

// AT_PHDR: the table's offset seen through the segment whose file bytes hold it (Linux reads no PT_PHDR).
TEST(theProgramHeadersAddressComesFromTheSegmentHoldingThem) {
    makeProgram();
    REQUIRE_EQUAL(check(), 0);
    CHECK_EQUAL(program.programHeaders, 0x400000u + ELF_HEADER_SIZE);
    putHeader(0, PT_LOAD, PF_R, 0, 0x400000, ELF_HEADER_SIZE, ELF_HEADER_SIZE, 0x1000);
    REQUIRE_EQUAL(check(), 0);
    CHECK_EQUAL(program.programHeaders, 0u);
}

TEST(aStaticPieIsPlannedAnywhere) {
    makeProgram();
    store16(file + 16, ET_DYN);
    store64(file + 24, 0x1000);
    putHeader(0, PT_LOAD, PF_R, 0, 0, 0x200, 0x200, 0x1000);
    putHeader(1, PT_LOAD, PF_R | PF_X, 0x1000, 0x1000, 0x80, 0x80, 0x1000);
    putHeader(2, PT_LOAD, PF_R | PF_W, 0x2010, 0x2010, 0xf0, 0x3000, 0x1000);
    REQUIRE_EQUAL(check(), 0);
    CHECK_EQUAL(program.type, ET_DYN);
    CHECK_EQUAL(program.programHeaders, ELF_HEADER_SIZE);
    CHECK_EQUAL(program.segmentCount, 3u);
}

// Linux's -ENOEXEC: a file too short, not ELF, not a program, not for x86-64; and ours, a file not 64-bit or not
// little-endian, which Linux's handler, built for x86-64's own files only, does not ask.
TEST(aHeaderNotAProgramsIsRefused) {
    makeProgram();
    CHECK_EQUAL(checkHeader(ELF_HEADER_SIZE - 1), -ENOEXEC);
    const size_t fields[] = {0, 1, 2, 3, 4, 5};
    for (size_t index = 0; index < sizeof fields / sizeof fields[0]; index++) {
        makeProgram();
        file[fields[index]] ^= 0x40;
        CHECK_EQUAL(checkHeader(FILE_SIZE), -ENOEXEC);
    }
    makeProgram();
    store16(file + 16, 1);
    CHECK_EQUAL(checkHeader(FILE_SIZE), -ENOEXEC);
    makeProgram();
    store16(file + 18, 3);
    CHECK_EQUAL(checkHeader(FILE_SIZE), -ENOEXEC);
}

// load_elf_phdrs: entries of 56 bytes, 1 to 73 of them, inside the file, the sum never wrapping.
TEST(aHeaderTableNotLinuxsIsRefused) {
    makeProgram();
    store16(file + 54, 64);
    CHECK_EQUAL(checkHeader(FILE_SIZE), -ENOEXEC);
    makeProgram();
    setCount(0);
    CHECK_EQUAL(checkHeader(FILE_SIZE), -ENOEXEC);
    makeProgram();
    setCount(ELF_PROGRAM_HEADERS_MAX + 1);
    CHECK_EQUAL(checkHeader(FILE_SIZE), -ENOEXEC);
    setCount(ELF_PROGRAM_HEADERS_MAX);
    CHECK_EQUAL(checkHeader(FILE_SIZE), 0);
    makeProgram();
    store64(file + 32, FILE_SIZE - 4 * ELF_PROGRAM_HEADER_SIZE + 1);
    CHECK_EQUAL(checkHeader(FILE_SIZE), -ENOEXEC);
    store64(file + 32, FILE_SIZE - 4 * ELF_PROGRAM_HEADER_SIZE);
    CHECK_EQUAL(checkHeader(FILE_SIZE), 0);
    store64(file + 32, UINT64_MAX - 8);
    CHECK_EQUAL(checkHeader(FILE_SIZE), -ENOEXEC);
}

// Linux's -EINVAL while mapping: more file than memory; offset and address apart within a page (vm_mmap).
TEST(aSegmentLinuxCannotMapIsRefused) {
    makeProgram();
    putHeader(2, PT_LOAD, PF_R | PF_W, 0x2010, 0x402010, 0x81, 0x80, 0x1000);
    CHECK_EQUAL(check(), -EINVAL);
    makeProgram();
    putHeader(2, PT_LOAD, PF_R | PF_W, 0x2018, 0x402010, 0x80, 0x3000, 0x1000);
    CHECK_EQUAL(check(), -EINVAL);
}

// The offset of a segment with no file part is never read, so it is not checked: Linux maps none.
TEST(aSegmentWithNoFilePartIgnoresItsOffset) {
    makeProgram();
    putHeader(2, PT_LOAD, PF_R | PF_W, 0xdead, 0x402010, 0, 0x3000, 0x1000);
    CHECK_EQUAL(check(), 0);
}

// BAD_ADDR(k) || p_memsz > TASK_SIZE || TASK_SIZE - p_memsz < k, and an entry past TASK_SIZE.
TEST(anExecutablePastUserSpaceIsRefused) {
    makeProgram();
    putHeader(2, PT_LOAD, PF_R | PF_W, 0, USER_END - 0x2ff0, 0, 0x3000, 0x1000);
    CHECK_EQUAL(check(), -EINVAL);
    putHeader(2, PT_LOAD, PF_R | PF_W, 0, USER_END - 0x3000, 0, 0x3000, 0x1000);
    CHECK_EQUAL(check(), 0);
    putHeader(2, PT_LOAD, PF_R | PF_W, 0, USER_END, 0, 0, 0x1000);
    CHECK_EQUAL(check(), -EINVAL);
    makeProgram();
    store64(file + 24, USER_END);
    CHECK_EQUAL(check(), -EINVAL);
}

// A position-independent program's place comes later, but no segment may be larger than user space or wrap.
TEST(aPieLargerThanUserSpaceIsRefused) {
    makeProgram();
    store16(file + 16, ET_DYN);
    putHeader(2, PT_LOAD, PF_R | PF_W, 0, 0x402010, 0, USER_END + 1, 0x1000);
    CHECK_EQUAL(check(), -EINVAL);
    putHeader(2, PT_LOAD, PF_R | PF_W, 0, UINT64_MAX - 0xfff, 0, 0x3000, 0x1000);
    CHECK_EQUAL(check(), -EINVAL);
}

// A segment ending on the last page leaves no room after it: its page's end, rounded up, would wrap to zero.
TEST(nothingFollowsASegmentOnTheLastPage) {
    makeProgram();
    store16(file + 16, ET_DYN);
    putHeader(1, PT_LOAD, PF_R | PF_X, 0, UINT64_MAX - 0xfff, 0, 0xfff, 0x1000);
    CHECK_EQUAL(check(), -EINVAL);
}

TEST(aProgramWithNoLoadableSegmentIsRefused) {
    makeProgram();
    putHeader(0, PT_GNU_STACK, PF_R | PF_W, 0, 0, 0, 0, 16);
    setCount(1);
    CHECK_EQUAL(check(), -EINVAL);
}

// Ours: a segment's bytes are copied from the file, so they must be in it; Linux maps them and faults later.
TEST(aSegmentPastTheFilesEndIsRefused) {
    makeProgram();
    putHeader(2, PT_LOAD, PF_R | PF_W, 0x2010, 0x402010, FILE_SIZE - 0x2010 + 1, 0x3000, 0x1000);
    CHECK_EQUAL(check(), -ENOEXEC);
    putHeader(2, PT_LOAD, PF_R | PF_W, 0x2010, 0x402010, FILE_SIZE - 0x2010, 0x3000, 0x1000);
    CHECK_EQUAL(check(), 0);
    putHeader(2, PT_LOAD, PF_R | PF_W, UINT64_MAX - 0xfff, 0x403000, 0x2000, 0x3000, 0x1000);
    CHECK_EQUAL(check(), -ENOEXEC);
}

// Ours: segments sorted (the ELF spec's order) and on no page in common, which FreeBSD refuses too; Linux would let
// the later overwrite the earlier.
TEST(segmentsOverlappingOrUnsortedAreRefused) {
    makeProgram();
    putHeader(2, PT_LOAD, PF_R | PF_W, 0x2010, 0x400010, 0xf0, 0x3000, 0x1000);
    CHECK_EQUAL(check(), -EINVAL);
    makeProgram();
    putHeader(1, PT_LOAD, PF_R | PF_X, 0x1080, 0x400080, 0x80, 0x80, 0x1000);
    CHECK_EQUAL(check(), -EINVAL);
    makeProgram();
    putHeader(1, PT_LOAD, PF_R | PF_X, 0x1300, 0x400300, 0x80, 0x80, 0x1000);
    CHECK_EQUAL(check(), -EINVAL);
    makeProgram();
    putHeader(1, PT_LOAD, PF_R | PF_X, 0x1000, 0x501000, 0x80, 0x80, 0x1000);
    CHECK_EQUAL(check(), -EINVAL);
}

// The largest power-of-two p_align, at least a page (Linux's maximum_alignment skips others); ours, at most 1 GiB,
// FreeBSD's largest page.
TEST(theAlignmentIsTheLargestPowerOfTwo) {
    makeProgram();
    putHeader(1, PT_LOAD, PF_R | PF_X, 0x1000, 0x401000, 0x80, 0x80, 0x200000);
    putHeader(2, PT_LOAD, PF_R | PF_W, 0x2010, 0x402010, 0xf0, 0x3000, 0x300000);
    REQUIRE_EQUAL(check(), 0);
    CHECK_EQUAL(program.alignment, 0x200000u);
    putHeader(1, PT_LOAD, PF_R | PF_X, 0x1000, 0x401000, 0x80, 0x80, 0);
    REQUIRE_EQUAL(check(), 0);
    CHECK_EQUAL(program.alignment, 0x1000u);
    putHeader(1, PT_LOAD, PF_R | PF_X, 0x1000, 0x401000, 0x80, 0x80, 0x40000000);
    CHECK_EQUAL(check(), 0);
    putHeader(1, PT_LOAD, PF_R | PF_X, 0x1000, 0x401000, 0x80, 0x80, 0x80000000);
    CHECK_EQUAL(check(), -EINVAL);
}

TEST(anExecutableStackIsAskedByGnuStack) {
    makeProgram();
    putHeader(3, PT_GNU_STACK, PF_R | PF_W | PF_X, 0, 0, 0, 0, 16);
    REQUIRE_EQUAL(check(), 0);
    CHECK_EQUAL(program.executableStack, true);
}

// Ours until dynamic programs load: Linux would load the named loader.
TEST(aProgramNeedingALoaderIsRefused) {
    makeProgram();
    putHeader(3, PT_INTERP, PF_R, 0x200, 0x400200, 28, 28, 1);
    CHECK_EQUAL(check(), -ENOEXEC);
}
