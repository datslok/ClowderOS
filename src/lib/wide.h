// 128-bit arithmetic the freestanding kernel lacks: Clang turns a 128-bit division into a call to compiler-rt's
// __udivti3, which the kernel does not link. x86's divq divides 128 bits by 64 in one instruction.
#pragma once

#include <stdint.h>

// dividend / divisor, or UINT64_MAX when the quotient does not fit 64 bits (where divq would fault with #DE).
static inline uint64_t wideDivide(unsigned __int128 dividend, uint64_t divisor) {
    uint64_t high = (uint64_t)(dividend >> 64);
    uint64_t low = (uint64_t)dividend;
    if (divisor == 0 || high >= divisor) {
        return UINT64_MAX;
    }
    uint64_t quotient;
    uint64_t remainder;
    __asm__("divq %4" : "=a"(quotient), "=d"(remainder) : "a"(low), "d"(high), "rm"(divisor));
    return quotient;
}
