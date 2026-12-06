#include "lib/errno.h"
#include "proc/exec.h"
#include "test.h"

#include <stdint.h>
#include <string.h>

// Where a program's parts go, Linux v6.12's formulas: arch/x86/mm/mmap.c's mmap_base and arch_mmap_rnd, mm/util.c's
// randomize_stack_top and randomize_page, arch_align_stack, fs/binfmt_elf.c's static-pie placement and break. Values
// computed from those formulas by a script, not by the code under test.

static constexpr uint64_t MIB = 1ull << 20;
static constexpr uint64_t USER_TOP = 0x7ffffffff000;

static struct ElfProgram program;
static uint64_t words[EXEC_RANDOM_WORDS];
static struct ExecLayout layout;

// A static program's three segments: headers, code, and data whose bss ends at 0x405010.
static void makeStatic(void) {
    program = (struct ElfProgram){.type = ET_EXEC, .entry = 0x401000, .alignment = 4096, .segmentCount = 3};
    program.segments[0] = (struct ElfSegment){.address = 0x400000, .fileSize = 0x200, .memorySize = 0x200};
    program.segments[1] = (struct ElfSegment){.address = 0x401000, .fileSize = 0x80, .memorySize = 0x80};
    program.segments[2] = (struct ElfSegment){.address = 0x402010, .fileSize = 0xf0, .memorySize = 0x3000};
}

// A static-pie linked at 0, spanning 0x5010 bytes, mapped as 0x6000 (Linux's total_mapping_size, page-aligned).
static void makePie(void) {
    makeStatic();
    program.type = ET_DYN;
    for (size_t index = 0; index < 3; index++) {
        program.segments[index].address -= 0x400000;
    }
}

static int pick(bool randomize, uint64_t word) {
    for (size_t index = 0; index < EXEC_RANDOM_WORDS; index++) {
        words[index] = word;
    }
    layout = (struct ExecLayout){};
    return execPickLayout(&program, 8 * MIB, randomize, words, &layout);
}

// norandmaps: the stack at the top of user space, mmap's base 128 MiB below it (the 9 MiB gap raised to Linux's
// floor), the break at the bss's end, page-aligned.
TEST(withoutRandomizationTheLayoutIsFixed) {
    makeStatic();
    REQUIRE_EQUAL(pick(false, UINT64_MAX), 0);
    CHECK_EQUAL(layout.stackTop, USER_TOP);
    CHECK_EQUAL(layout.mmapBase, 0x7ffff7fff000u);
    // __TASK_UNMAPPED_BASE: a third of user space, page-aligned.
    CHECK_EQUAL(layout.mmapLegacyBase, 0x2aaaaaaab000u);
    CHECK_EQUAL(layout.bias, 0u);
    CHECK_EQUAL(layout.brk, 0x406000u);
}

// Random words of 0: the stack stays on top, but mmap's base leaves room for the stack's 16 GiB of randomization,
// and the break is a page past the bss.
TEST(randomWordsOfZeroGiveTheLowestShifts) {
    makeStatic();
    REQUIRE_EQUAL(pick(true, 0), 0);
    CHECK_EQUAL(layout.stackTop, USER_TOP);
    CHECK_EQUAL(layout.mmapBase, 0x7ffbff700000u);
    CHECK_EQUAL(layout.mmapLegacyBase, 0x2aaaaaaab000u);
    CHECK_EQUAL(layout.brk, 0x406000u + 0x1000);
}

// All ones: the stack 16 GiB less a page down and one more for the sub-page shift, mmap's base 28 bits of pages down,
// the break nearly 1 GiB up.
TEST(randomWordsOfOnesGiveTheHighestShifts) {
    makeStatic();
    REQUIRE_EQUAL(pick(true, UINT64_MAX), 0);
    CHECK_EQUAL(layout.stackTop, 0x7ffbffffe000u);
    CHECK_EQUAL(layout.mmapBase, 0x7efbff701000u);
    // mmap_legacy_base: the same shift, upward.
    CHECK_EQUAL(layout.mmapLegacyBase, 0x2aaaaaaab000u + 0xfffffff000u);
    CHECK_EQUAL(layout.brk, 0x407000u + 0x3ffff000);
}

// Each shift uses its own word.
TEST(eachShiftTakesItsOwnWord) {
    makeStatic();
    pick(true, 0);
    words[EXEC_RANDOM_STACK] = 1;
    REQUIRE_EQUAL(execPickLayout(&program, 8 * MIB, true, words, &layout), 0);
    CHECK_EQUAL(layout.stackTop, USER_TOP - 0x1000);
    CHECK_EQUAL(layout.mmapBase, 0x7ffbff700000u);
    pick(true, 0);
    words[EXEC_RANDOM_STACK_ALIGN] = 4097;
    REQUIRE_EQUAL(execPickLayout(&program, 8 * MIB, true, words, &layout), 0);
    CHECK_EQUAL(layout.stackTop, USER_TOP - 0x1000);
    pick(true, 0);
    words[EXEC_RANDOM_MMAP] = 1;
    REQUIRE_EQUAL(execPickLayout(&program, 8 * MIB, true, words, &layout), 0);
    CHECK_EQUAL(layout.mmapBase, 0x7ffbff700000u - 0x1000);
    CHECK_EQUAL(layout.stackTop, USER_TOP);
    pick(true, 0);
    words[EXEC_RANDOM_BREAK] = 3;
    REQUIRE_EQUAL(execPickLayout(&program, 8 * MIB, true, words, &layout), 0);
    CHECK_EQUAL(layout.brk, 0x407000u + 0x3000);
}

// An unlimited stack: the gap would wrap, so it stays, and is cut to 5/6 of user space.
TEST(anUnlimitedStackLimitsTheGapToFiveSixths) {
    makeStatic();
    for (size_t index = 0; index < EXEC_RANDOM_WORDS; index++) {
        words[index] = 0;
    }
    REQUIRE_EQUAL(execPickLayout(&program, UINT64_MAX, true, words, &layout), 0);
    CHECK_EQUAL(layout.mmapBase, 0x155555556000u);
}

// A static-pie goes just below mmap's base, as Linux's top-down search puts it; its break at ELF_ET_DYN_BASE, rounded
// up to a page, then up to 1 GiB on.
TEST(aStaticPieGoesBelowTheMmapBase) {
    makePie();
    REQUIRE_EQUAL(pick(true, 0), 0);
    CHECK_EQUAL(layout.bias, 0x7ffbff6fa000u);
    CHECK_EQUAL(layout.brk, 0x555555555000u);
    REQUIRE_EQUAL(pick(true, UINT64_MAX), 0);
    CHECK_EQUAL(layout.brk, 0x555555954000u);
    // Without randomization: below the fixed base, its break after its bss, which ends at the base.
    REQUIRE_EQUAL(pick(false, 0), 0);
    CHECK_EQUAL(layout.bias, 0x7ffff7fff000u - 0x6000);
    CHECK_EQUAL(layout.brk, 0x7ffff7fff000u);
}

// An alignment over a page: the place found, rounded down to it.
TEST(aStaticPiesAlignmentIsHonoured) {
    makePie();
    program.alignment = 2 * MIB;
    REQUIRE_EQUAL(pick(true, 0), 0);
    CHECK_EQUAL(layout.bias, 0x7ffbff600000u);
}

// A static-pie not first at 0: its first page goes where the search found room.
TEST(aStaticPieLinkedHigherMovesByItsFirstPage) {
    makePie();
    for (size_t index = 0; index < 3; index++) {
        program.segments[index].address += 0x10000;
    }
    REQUIRE_EQUAL(pick(true, 0), 0);
    CHECK_EQUAL(layout.bias, 0x7ffbff6fa000u - 0x10000);
}

// No room below mmap's base above Linux's mmap_min_addr (64 KiB): -ENOMEM, as its search fails.
TEST(aStaticPieTooBigIsEnomem) {
    makePie();
    program.segments[2].memorySize = 0x7ffbff700000 - 0x2010 - 0x10000 + 1;
    CHECK_EQUAL(pick(true, 0), -ENOMEM);
    program.segments[2].memorySize -= 0x1000;
    CHECK_EQUAL(pick(true, 0), 0);
    CHECK_EQUAL(layout.bias, 0x10000u);
}
