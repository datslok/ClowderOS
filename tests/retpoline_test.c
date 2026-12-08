// Calls and jumps by pointer rewritten at boot (arch/retpoline.h): each form's bytes, those ITS would reach moved, a
// list that disagrees with the code refused before anything is written. The thunk itself runs in tests/switch_test.c,
// under a new thread's start.
#include "arch/retpoline.h"
#include "lib/errno.h"
#include "thunk_code.h"

static constexpr size_t CALL = 5;
// Right after the call, so the call's 8-byte store covers its first bytes.
static constexpr size_t JUMP = CALL + THUNK_BRANCH_LENGTH;
// Two cache lines of jumps against ITS.
static constexpr size_t ITS_JUMPS = 320;
static constexpr size_t ITS_LINES = 2;

static const uint8_t PLAIN_CALL[] = {0x2e, 0x2e, 0x2e, 0x41, 0xff, 0xd3};
static const uint8_t PLAIN_JUMP[] = {0x41, 0xff, 0xe3, 0xcc, 0xcc, 0xcc};
static const uint8_t ITS_JUMP[] = {0x41, 0xff, 0xe3, 0xcc};

static struct RetpolineCode noBranches(enum IndirectForm form) {
    struct RetpolineCode retpolines = {
        .places = emptyCode(),
        .form = form,
        .itsJumps = (uintptr_t)&code[ITS_JUMPS],
        .itsLines = ITS_LINES,
    };
    for (size_t line = 0; line < ITS_LINES; line++) {
        for (size_t at = 32; at < 64; at += sizeof(ITS_JUMP)) {
            memcpy(&code[ITS_JUMPS + line * 64 + at], ITS_JUMP, sizeof(ITS_JUMP));
        }
    }
    memcpy(view, code, sizeof(code));
    return retpolines;
}

static struct RetpolineCode setUp(enum IndirectForm form) {
    struct RetpolineCode retpolines = noBranches(form);
    addBranch(&retpolines.places, CALL, 0xe8);
    addBranch(&retpolines.places, JUMP, 0xe9);
    return retpolines;
}

// Only the two places change, only in the view, and the check passes once the code is as the view.
static void checkWritten(enum IndirectForm form, const uint8_t *call, const uint8_t *jump) {
    struct RetpolineCode retpolines = setUp(form);
    uint8_t before[CODE_SIZE];
    uint8_t expected[CODE_SIZE];
    memcpy(before, code, sizeof(code));
    memcpy(expected, code, sizeof(code));
    memcpy(&expected[CALL], call, THUNK_BRANCH_LENGTH);
    memcpy(&expected[JUMP], jump, THUNK_BRANCH_LENGTH);
    CHECK(!retpolineHolds(&retpolines));
    CHECK_EQUAL(retpolineApply(&retpolines), 0);
    checkViewThenRun(expected, before);
    CHECK(retpolineHolds(&retpolines));
    code[JUMP + THUNK_BRANCH_LENGTH - 1] ^= 1;
    CHECK(!retpolineHolds(&retpolines));
}

// Linux's bytes (emit_indirect): the call padded with CS prefixes, the jump with int3 after it.
TEST(plainBranchesByPointerAreOneInstruction) {
    checkWritten(INDIRECT_PLAIN, PLAIN_CALL, PLAIN_JUMP);
}

TEST(lfenceBranchesByPointerFillTheirPlace) {
    static const uint8_t LFENCE_CALL[] = {0x0f, 0xae, 0xe8, 0x41, 0xff, 0xd3};
    static const uint8_t LFENCE_JUMP[] = {0x0f, 0xae, 0xe8, 0x41, 0xff, 0xe3};
    checkWritten(INDIRECT_LFENCE, LFENCE_CALL, LFENCE_JUMP);
}

// As in Linux, where the LFENCE form turns ITS's defence off.
TEST(againstItsOnlyPlainBranchesAreMoved) {
    struct RetpolineCode retpolines = setUp(INDIRECT_LFENCE);
    retpolines.avoidFirstHalf = true;
    CHECK_EQUAL(retpolineApply(&retpolines), 0);
    memcpy(code, view, sizeof(code));
    CHECK(retpolineHolds(&retpolines));
}

// Against ITS too: a retpoline holds no branch by pointer.
TEST(retpolinesAreLeftAsCompiled) {
    struct RetpolineCode retpolines = setUp(INDIRECT_RETPOLINE);
    retpolines.avoidFirstHalf = true;
    CHECK_EQUAL(retpolineApply(&retpolines), 0);
    CHECK_EQUAL(memcmp(view, code, sizeof(view)), 0);
    CHECK(retpolineHolds(&retpolines));
    code[JUMP + 2]++;
    CHECK(!retpolineHolds(&retpolines));
}

// One place at each offset in a line, its plain form ending last bytes on: moved where that end is in a first half,
// the next line's too.
static void checkEachOffset(uint8_t opcode, const uint8_t *plain, size_t last) {
    for (size_t offset = 0; offset < 64; offset++) {
        struct RetpolineCode retpolines = noBranches(INDIRECT_PLAIN);
        retpolines.avoidFirstHalf = true;
        size_t place = 64 + offset;
        addBranch(&retpolines.places, place, opcode);
        uint8_t before[CODE_SIZE];
        uint8_t expected[CODE_SIZE];
        memcpy(before, code, sizeof(code));
        memcpy(expected, code, sizeof(code));
        bool moved = offset < 32 - last || offset >= 64 - last;
        if (moved) {
            branchFrom(expected, place, opcode, ITS_JUMPS + 32);
        } else {
            memcpy(&expected[place], plain, THUNK_BRANCH_LENGTH);
        }
        CHECK_EQUAL(retpolineApply(&retpolines), moved ? 1 : 0);
        checkViewThenRun(expected, before);
        CHECK(retpolineHolds(&retpolines));
        // The plain form where ITS reaches is seen.
        memcpy(&code[place], plain, THUNK_BRANCH_LENGTH);
        CHECK_EQUAL(retpolineHolds(&retpolines), !moved);
    }
}

TEST(againstItsACallEndingInAFirstHalfIsMoved) {
    checkEachOffset(0xe8, PLAIN_CALL, 5);
}

TEST(againstItsAJumpEndingInAFirstHalfIsMoved) {
    checkEachOffset(0xe9, PLAIN_JUMP, 2);
}

// Ten jumps at the starts of lines' first halves: eight fill the first line's second half, two go on in the next.
static struct RetpolineCode tenInFirstHalves(void) {
    struct RetpolineCode retpolines = noBranches(INDIRECT_PLAIN);
    retpolines.avoidFirstHalf = true;
    for (size_t index = 0; index < 10; index++) {
        addBranch(&retpolines.places, index / 4 * 64 + index % 4 * THUNK_BRANCH_LENGTH, 0xe9);
    }
    return retpolines;
}

TEST(againstItsEachMovedBranchHasItsOwnJump) {
    struct RetpolineCode retpolines = tenInFirstHalves();
    uint8_t before[CODE_SIZE];
    uint8_t expected[CODE_SIZE];
    memcpy(before, code, sizeof(code));
    memcpy(expected, code, sizeof(code));
    for (size_t index = 0; index < 10; index++) {
        size_t jump = index < 8 ? ITS_JUMPS + 32 + index * 4 : ITS_JUMPS + 96 + (index - 8) * 4;
        branchFrom(expected, index / 4 * 64 + index % 4 * THUNK_BRANCH_LENGTH, 0xe9, jump);
    }
    CHECK_EQUAL(retpolineApply(&retpolines), 10);
    checkViewThenRun(expected, before);
    CHECK(retpolineHolds(&retpolines));
    // What the last one's jump holds is checked too.
    code[ITS_JUMPS + 96 + 4] ^= 1;
    CHECK(!retpolineHolds(&retpolines));
}

static void checkRefused(const struct RetpolineCode *retpolines) {
    uint8_t before[CODE_SIZE];
    memcpy(before, view, sizeof(view));
    CHECK_EQUAL(retpolineApply(retpolines), -EINVAL);
    CHECK_EQUAL(memcmp(view, before, sizeof(view)), 0);
}

// Refused on every CPU, so such a build never waits for one with ITS.
TEST(tooFewJumpsAgainstItsAreRefused) {
    struct RetpolineCode retpolines = tenInFirstHalves();
    retpolines.itsLines = 1;
    checkRefused(&retpolines);
    retpolines.avoidFirstHalf = false;
    retpolines.form = INDIRECT_RETPOLINE;
    checkRefused(&retpolines);
    // Not at a cache line's start.
    retpolines = tenInFirstHalves();
    retpolines.itsJumps += 32;
    checkRefused(&retpolines);
}

// The last place is the bad one, so a patcher checking as it writes would have written the first.
TEST(aListNotMatchingTheCodeIsRefusedBeforeAnythingIsWritten) {
    struct RetpolineCode retpolines = setUp(INDIRECT_PLAIN);
    rows[1]++;
    checkRefused(&retpolines);
    // No CS prefix; neither a call nor a jump; a byte past the thunk.
    for (size_t byte = 0; byte < 3; byte++) {
        retpolines = setUp(INDIRECT_PLAIN);
        code[JUMP + byte] += 2;
        checkRefused(&retpolines);
    }
    // Its last byte past the code's end; the first place before its start.
    retpolines = setUp(INDIRECT_PLAIN);
    retpolines.places.end = (uintptr_t)&code[JUMP + THUNK_BRANCH_LENGTH - 1];
    checkRefused(&retpolines);
    retpolines = setUp(INDIRECT_PLAIN);
    retpolines.places.start = (uintptr_t)&code[CALL + 1];
    checkRefused(&retpolines);
    // An empty list: the link lost it.
    retpolines = setUp(INDIRECT_PLAIN);
    retpolines.places.count = 0;
    checkRefused(&retpolines);
    // Refused where nothing would be written too.
    retpolines = setUp(INDIRECT_RETPOLINE);
    rows[1]++;
    checkRefused(&retpolines);
}
