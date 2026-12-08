// Zen 1 and 2's returns (arch/zen2_return.S): the CPU drops a planted guess only if the return starts a cache line and
// lies inside the untraining's instruction, so the bytes are checked against Linux's (retbleed_untrain_ret,
// srso_untrain_ret).
#include "arch/safe_return.h"
#include "arch/zen2_return.h"
#include "lib/memory.h"
#include "test.h"

#include <stdint.h>

static int32_t distanceAt(const char *bytes) {
    int32_t distance;
    memcpy(&distance, bytes, sizeof(distance));
    return distance;
}

TEST(zen2sReturnsStartACacheLine) {
    CHECK_EQUAL((uintptr_t)retbleedReturn % 64, (uintptr_t)0);
    CHECK_EQUAL((uintptr_t)zen2SafeReturn % 64, (uintptr_t)0);
}

// test $0xcc, %bl, its last two bytes the ret and int3; lfence; jmp back to the ret; int3.
TEST(retbleedsUntrainingIsLinuxsBytes) {
    const uint8_t expected[] = {0xf6, 0xc3, 0xcc, 0x0f, 0xae, 0xe8, 0xeb, 0xf9, 0xcc};
    CHECK_EQUAL(retbleedReturn - retbleedUntrain, (ptrdiff_t)1);
    CHECK_EQUAL(memcmp(retbleedUntrain, expected, sizeof(expected)), 0);
}

// movabs $..., %rax, whose number is lea 8(%rsp), %rsp; ret; int3; int3. Then lfence; call to the lea; ud2.
TEST(zen2sUntrainingIsLinuxsBytes) {
    const uint8_t expected[] = {0x48, 0xb8, 0x48, 0x8d, 0x64, 0x24, 0x08, 0xc3, 0xcc, 0xcc, 0x0f, 0xae, 0xe8, 0xe8};
    CHECK_EQUAL(zen2SafeReturn - zen2Untrain, (ptrdiff_t)2);
    CHECK_EQUAL(memcmp(zen2Untrain, expected, sizeof(expected)), 0);
    CHECK_EQUAL((uint8_t)zen2SafeReturn[SAFE_RETURN_RET], (uint8_t)0xc3);
    CHECK_EQUAL(zen2Untrain + 18 + distanceAt(zen2Untrain + 14), zen2SafeReturn);
    CHECK_EQUAL(memcmp(zen2Untrain + 18, "\x0f\x0b", 2), 0);
}

TEST(zen2sThunkCallsTheSafeReturnAndTraps) {
    CHECK_EQUAL((uint8_t)zen2ReturnThunk[0], (uint8_t)0xe8);
    CHECK_EQUAL(zen2ReturnThunk + 5 + distanceAt(zen2ReturnThunk + 1), zen2SafeReturn);
    CHECK_EQUAL(memcmp(zen2ReturnThunk + 5, "\x0f\x0b", 2), 0);
}

// Each run as an entry or a function's end would: back to the caller, the stack even.
TEST(zen2sReturnsAndUntrainingsComeBack) {
    const char *const called[] = {retbleedUntrain, retbleedReturn, zen2Untrain, zen2ReturnThunk};
    for (size_t index = 0; index < sizeof(called) / sizeof(called[0]); index++) {
        uint64_t before;
        uint64_t after;
        __asm__ volatile("movq %%rsp, %[before]\n\t" "callq *%[called]\n\t" "movq %%rsp, %[after]"
                         : [before] "=&r"(before), [after] "=&r"(after)
                         : [called] "r"(called[index])
                         : "rax", "memory", "cc");
        CHECK_EQUAL(after, before);
    }
}
