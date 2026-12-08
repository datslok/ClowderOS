// Calls and jumps by pointer rewritten at boot (arch/retpoline.h): each form's bytes, a list that disagrees with the
// code refused before anything is written. The thunk itself runs in tests/switch_test.c, under a new thread's start.
#include "arch/retpoline.h"
#include "lib/errno.h"
#include "lib/memory.h"
#include "test.h"

static constexpr size_t CODE_SIZE = 64;
static constexpr size_t THUNK = 48;
static constexpr size_t CALL = 5;
// Right after the call, so the call's 8-byte store covers its first bytes.
static constexpr size_t JUMP = CALL + RETPOLINE_LENGTH;
static constexpr uint8_t FILLER = 0x90;
static constexpr uint8_t CALL_OPCODE = 0xe8;
static constexpr uint8_t JUMP_OPCODE = 0xe9;

// The code as it runs, and its writable view: another copy here, as in tests/patch_test.c.
static uint8_t code[CODE_SIZE];
static uint8_t view[CODE_SIZE];
static int32_t places[2];

static void branchToThunk(size_t place, uint8_t opcode) {
    int32_t distance = (int32_t)(THUNK - (place + RETPOLINE_LENGTH));
    code[place] = 0x2e;
    code[place + 1] = opcode;
    memcpy(&code[place + 2], &distance, sizeof(distance));
}

static struct RetpolineCode setUp(enum IndirectForm form) {
    memset(code, FILLER, sizeof(code));
    branchToThunk(CALL, CALL_OPCODE);
    branchToThunk(JUMP, JUMP_OPCODE);
    memcpy(view, code, sizeof(code));
    places[0] = (int32_t)((intptr_t)&code[CALL] - (intptr_t)&places[0]);
    places[1] = (int32_t)((intptr_t)&code[JUMP] - (intptr_t)&places[1]);
    return (struct RetpolineCode){
        .places = places,
        .count = 2,
        .start = (uintptr_t)code,
        .end = (uintptr_t)code + CODE_SIZE,
        .toWritable = (ptrdiff_t)((uintptr_t)view - (uintptr_t)code),
        .thunk = (uintptr_t)&code[THUNK],
        .form = form,
    };
}

// Only the two places change, only in the view, and the check passes once the code is as the view.
static void checkWritten(enum IndirectForm form, const uint8_t *call, const uint8_t *jump) {
    struct RetpolineCode retpolines = setUp(form);
    uint8_t before[CODE_SIZE];
    uint8_t expected[CODE_SIZE];
    memcpy(before, code, sizeof(code));
    memcpy(expected, code, sizeof(code));
    memcpy(&expected[CALL], call, RETPOLINE_LENGTH);
    memcpy(&expected[JUMP], jump, RETPOLINE_LENGTH);
    CHECK(!retpolineHolds(&retpolines));
    CHECK_EQUAL(retpolineApply(&retpolines), 0);
    CHECK_EQUAL(memcmp(view, expected, sizeof(view)), 0);
    CHECK_EQUAL(memcmp(code, before, sizeof(code)), 0);
    memcpy(code, view, sizeof(code));
    CHECK(retpolineHolds(&retpolines));
    code[JUMP + RETPOLINE_LENGTH - 1] ^= 1;
    CHECK(!retpolineHolds(&retpolines));
}

// Linux's bytes (emit_indirect): the call padded with CS prefixes, the jump with int3 after it.
TEST(plainBranchesByPointerAreOneInstruction) {
    static const uint8_t PLAIN_CALL[] = {0x2e, 0x2e, 0x2e, 0x41, 0xff, 0xd3};
    static const uint8_t PLAIN_JUMP[] = {0x41, 0xff, 0xe3, 0xcc, 0xcc, 0xcc};
    checkWritten(INDIRECT_PLAIN, PLAIN_CALL, PLAIN_JUMP);
}

TEST(lfenceBranchesByPointerFillTheirPlace) {
    static const uint8_t LFENCE_CALL[] = {0x0f, 0xae, 0xe8, 0x41, 0xff, 0xd3};
    static const uint8_t LFENCE_JUMP[] = {0x0f, 0xae, 0xe8, 0x41, 0xff, 0xe3};
    checkWritten(INDIRECT_LFENCE, LFENCE_CALL, LFENCE_JUMP);
}

TEST(retpolinesAreLeftAsCompiled) {
    struct RetpolineCode retpolines = setUp(INDIRECT_RETPOLINE);
    CHECK_EQUAL(retpolineApply(&retpolines), 0);
    CHECK_EQUAL(memcmp(view, code, sizeof(view)), 0);
    CHECK(retpolineHolds(&retpolines));
    code[JUMP + 2]++;
    CHECK(!retpolineHolds(&retpolines));
}

static void checkRefused(const struct RetpolineCode *retpolines) {
    uint8_t before[CODE_SIZE];
    memcpy(before, view, sizeof(view));
    CHECK_EQUAL(retpolineApply(retpolines), -EINVAL);
    CHECK_EQUAL(memcmp(view, before, sizeof(view)), 0);
}

// The last place is the bad one, so a patcher checking as it writes would have written the first.
TEST(aListNotMatchingTheCodeIsRefusedBeforeAnythingIsWritten) {
    struct RetpolineCode retpolines = setUp(INDIRECT_PLAIN);
    places[1]++;
    checkRefused(&retpolines);
    // No CS prefix; neither a call nor a jump; a byte past the thunk.
    for (size_t byte = 0; byte < 3; byte++) {
        retpolines = setUp(INDIRECT_PLAIN);
        code[JUMP + byte] += 2;
        checkRefused(&retpolines);
    }
    // Its last byte past the code's end; the first place before its start.
    retpolines = setUp(INDIRECT_PLAIN);
    retpolines.end = (uintptr_t)&code[JUMP + RETPOLINE_LENGTH - 1];
    checkRefused(&retpolines);
    retpolines = setUp(INDIRECT_PLAIN);
    retpolines.start = (uintptr_t)&code[CALL + 1];
    checkRefused(&retpolines);
    // An empty list: the link lost it.
    retpolines = setUp(INDIRECT_PLAIN);
    retpolines.count = 0;
    checkRefused(&retpolines);
    // Refused where nothing would be written too.
    retpolines = setUp(INDIRECT_RETPOLINE);
    places[1]++;
    checkRefused(&retpolines);
}
