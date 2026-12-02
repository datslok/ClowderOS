// 128-bit division by divq (lib/wide.h).
#include "lib/wide.h"
#include "test.h"

TEST(aWideDividendIsDividedExactly) {
    unsigned __int128 dividend = (unsigned __int128)1'000'000'000 << 32;
    CHECK_EQUAL(wideDivide(dividend, 3'000'000'000), 1431655765);
    CHECK_EQUAL(wideDivide(((unsigned __int128)5 << 64) + 7, 10), 0x8000000000000000u);
}

// divq would fault with #DE: the quotient past 64 bits, or no divisor.
TEST(aQuotientPastSixtyFourBitsSaturates) {
    CHECK_EQUAL(wideDivide((unsigned __int128)3 << 64, 3), UINT64_MAX);
    CHECK_EQUAL(wideDivide(42, 0), UINT64_MAX);
}
