// The kernel's returns rewritten at boot (arch/returns.h): plain, or left as jumps where ITS would reach them.
#include "arch/returns.h"
#include "lib/errno.h"
#include "thunk_code.h"

static const uint8_t PLAIN[] = {0xc3, 0xcc, 0xcc, 0xcc, 0xcc, 0xcc};

// Two, side by side, so the first's 8-byte store covers the second's first bytes.
static constexpr size_t FIRST = 5;
static constexpr size_t SECOND = FIRST + THUNK_BRANCH_LENGTH;

static struct ReturnCode twoReturns(void) {
    struct ReturnCode returns = {.places = emptyCode()};
    addBranch(&returns.places, FIRST, 0xe9);
    addBranch(&returns.places, SECOND, 0xe9);
    return returns;
}

// Linux's bytes (patch_return).
TEST(returnsBecomePlainWithInt3After) {
    struct ReturnCode returns = twoReturns();
    uint8_t before[CODE_SIZE];
    uint8_t expected[CODE_SIZE];
    memcpy(before, code, sizeof(code));
    memcpy(expected, code, sizeof(code));
    memcpy(&expected[FIRST], PLAIN, sizeof(PLAIN));
    memcpy(&expected[SECOND], PLAIN, sizeof(PLAIN));
    CHECK(!returnsHold(&returns));
    CHECK_EQUAL(returnsApply(&returns), 0);
    checkViewThenRun(expected, before);
    CHECK(returnsHold(&returns));
    code[SECOND + THUNK_BRANCH_LENGTH - 1] ^= 1;
    CHECK(!returnsHold(&returns));
}

// The return is the place's first byte, so that byte's half of its line decides.
TEST(againstItsReturnsInAFirstHalfKeepTheirJump) {
    for (size_t offset = 0; offset < 64; offset++) {
        struct ReturnCode returns = {.places = emptyCode(), .avoidFirstHalf = true};
        size_t place = 64 + offset;
        addBranch(&returns.places, place, 0xe9);
        uint8_t before[CODE_SIZE];
        uint8_t expected[CODE_SIZE];
        memcpy(before, code, sizeof(code));
        memcpy(expected, code, sizeof(code));
        if (offset >= 32) {
            memcpy(&expected[place], PLAIN, sizeof(PLAIN));
        }
        CHECK_EQUAL(returnsApply(&returns), offset < 32 ? 1 : 0);
        checkViewThenRun(expected, before);
        CHECK(returnsHold(&returns));
        // The other form there is seen: a plain return in the first half, a jump left in the second.
        memcpy(&code[place], offset < 32 ? PLAIN : &before[place], THUNK_BRANCH_LENGTH);
        CHECK(!returnsHold(&returns));
        // A jump elsewhere too.
        memcpy(&code[place], &before[place], THUNK_BRANCH_LENGTH);
        code[place + 2]++;
        CHECK(!returnsHold(&returns));
    }
}

// Every return, those ITS would not reach too: safe RET wins over ITS's defence, as in Linux.
TEST(withSafeReturnsEveryReturnJumpsToTheSafeOne) {
    for (int avoidFirstHalf = 0; avoidFirstHalf < 2; avoidFirstHalf++) {
        struct ReturnCode returns = twoReturns();
        addBranch(&returns.places, 64 + 40, 0xe9);
        returns.avoidFirstHalf = avoidFirstHalf != 0;
        // Outside the code, as it is mapped apart.
        returns.safeReturn = (uintptr_t)code + 0x104000;
        uint8_t before[CODE_SIZE];
        uint8_t expected[CODE_SIZE];
        memcpy(before, code, sizeof(code));
        memcpy(expected, code, sizeof(code));
        branchFrom(expected, FIRST, 0xe9, 0x104000);
        branchFrom(expected, SECOND, 0xe9, 0x104000);
        branchFrom(expected, 64 + 40, 0xe9, 0x104000);
        CHECK(!returnsHold(&returns));
        CHECK_EQUAL(returnsApply(&returns), 0);
        checkViewThenRun(expected, before);
        CHECK(returnsHold(&returns));
        memcpy(&code[SECOND], PLAIN, sizeof(PLAIN));
        CHECK(!returnsHold(&returns));
    }
}

static void checkRefused(const struct ReturnCode *returns) {
    uint8_t before[CODE_SIZE];
    memcpy(before, view, sizeof(view));
    CHECK_EQUAL(returnsApply(returns), -EINVAL);
    CHECK_EQUAL(memcmp(view, before, sizeof(view)), 0);
}

TEST(aReturnListNotMatchingTheCodeIsRefusedBeforeAnythingIsWritten) {
    struct ReturnCode returns = twoReturns();
    rows[1]++;
    checkRefused(&returns);
    // A call to the thunk is no return.
    returns = twoReturns();
    code[SECOND + 1] = 0xe8;
    checkRefused(&returns);
    returns = twoReturns();
    returns.places.count = 0;
    checkRefused(&returns);
    // A safe return farther than a jump reaches, on either side.
    returns = twoReturns();
    returns.safeReturn = (uintptr_t)code + (1ull << 31) + 64;
    checkRefused(&returns);
    returns.safeReturn = (uintptr_t)code - (1ull << 31);
    checkRefused(&returns);
    // The thunk itself where ITS reaches: refused on every CPU.
    returns = (struct ReturnCode){.places = emptyCode()};
    returns.places.thunk -= 32;
    addBranch(&returns.places, FIRST, 0xe9);
    branchFrom(code, FIRST, 0xe9, THUNK - 32);
    checkRefused(&returns);
}
