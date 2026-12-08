// The safe return's page (arch/safe_return.S): Zen 3 and 4 only evict a trained guess if its two functions have just
// these addresses and lengths, so the bytes are checked against Linux's (srso_alias_untrain_ret, srso_alias_safe_ret).
#include "arch/safe_return.h"
#include "lib/memory.h"
#include "test.h"

#include <stdint.h>

static const uint8_t *page(void) {
    return (const uint8_t *)safeReturnPage;
}

// Bits 2, 8, 14 and 20, all that may differ between two addresses sharing the predictor's slot.
TEST(theSafeReturnDiffersFromItsPartnerInTheFourBitsAlone) {
    CHECK_EQUAL(SAFE_RETURN_AT, 1 << 2 | 1 << 8 | 1 << 14 | 1 << 20);
    CHECK_EQUAL((uintptr_t)safeReturnPage % 4096, (uintptr_t)0);
    CHECK_EQUAL(safeReturnSequence - safeReturnPage, (ptrdiff_t)(SAFE_RETURN_AT % 4096));
}

// lea 8(%rsp), %rsp; ret; int3; then the thunk: call back to the lea; ud2.
TEST(theSafeReturnIsLinuxsBytes) {
    const uint8_t expected[] = {0x48, 0x8d, 0x64, 0x24, 0x08, 0xc3, 0xcc, 0xe8, 0xf4, 0xff, 0xff, 0xff, 0x0f, 0x0b};
    CHECK_EQUAL(memcmp(safeReturnSequence, expected, sizeof(expected)), 0);
    CHECK_EQUAL(safeReturnThunk - safeReturnSequence, (ptrdiff_t)7);
}

// A 2-byte NOP, LFENCE, then a jump whose place pairs with the ret's, to the thunk in the other mapping.
TEST(theUntrainingJumpsToTheThunkWhereItIsMapped) {
    const uint8_t expected[] = {0x66, 0x90, 0x0f, 0xae, 0xe8, 0xe9};
    CHECK_EQUAL(memcmp(page(), expected, sizeof(expected)), 0);
    int32_t distance;
    memcpy(&distance, page() + 6, sizeof(distance));
    CHECK_EQUAL(10 + distance, (int32_t)(SAFE_RETURN_AT + 7));
}

// The rest of the page stops whatever runs into it.
TEST(theRestOfTheSafeReturnsPageIsInt3) {
    for (size_t at = 10; at < 4096; at++) {
        if (at < SAFE_RETURN_AT % 4096 || at >= SAFE_RETURN_AT % 4096 + 14) {
            REQUIRE_EQUAL(page()[at], (uint8_t)0xcc);
        }
    }
}
