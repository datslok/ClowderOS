// Copies from user memory (arch/user_access.h): Linux v6.12's __access_ok on x86-64 with 4-level paging, and
// copy_from_user's result and zeroing. Windows' own addresses lie below 2^47, so they stand in for user memory here;
// faults in the copy are the boot test's (init/user_tests.c).
#include "arch/user_access.h"
#include "test.h"

#include <string.h>

// USER_PTR_MAX is 2^47 - 4096 - 1: a range may end, one past its last byte, there and no further.
TEST(aRangeMayEndAtLinuxsUserPointerMax) {
    CHECK_EQUAL(USER_POINTER_MAX, 0x7fffffffefffull);
    CHECK(userAccessOk(0, 0));
    CHECK(userAccessOk(0x400000, 4096));
    CHECK(userAccessOk(USER_POINTER_MAX - 16, 16));
    CHECK(userAccessOk(USER_POINTER_MAX, 0));
    CHECK(!userAccessOk(USER_POINTER_MAX - 16, 17));
    CHECK(!userAccessOk(USER_POINTER_MAX + 1, 0));
}

// Kernel addresses, the non-canonical hole, and a size wrapping the end past 2^64 back into user space.
TEST(kernelAddressesAndWrappedRangesAreRefused) {
    CHECK(!userAccessOk(0xffff800000000000, 8));
    CHECK(!userAccessOk(0xffffffff80000000, 0));
    CHECK(!userAccessOk(0x0000800000000000, 1));
    CHECK(!userAccessOk(0x1000, UINT64_MAX));
    CHECK(!userAccessOk(0x1000, UINT64_MAX - 0xfff + 0x10));
}

TEST(aWholeCopyReturnsZeroWithEveryByte) {
    const char source[] = "Hello, world!\n";
    char copy[sizeof(source)] = {};
    CHECK_EQUAL(copyFromUser(copy, (uint64_t)(uintptr_t)source, sizeof(source)), (size_t)0);
    CHECK_EQUAL((const char *)copy, (const char *)source);
    CHECK_EQUAL(copyFromUser(copy, (uint64_t)(uintptr_t)source, 0), (size_t)0);
}

// A refused range copies nothing and zeroes all of to, as Linux's _copy_from_user's fail path.
TEST(aRefusedRangeCopiesNothingAndZeroesTo) {
    char copy[16];
    memset(copy, 'x', sizeof(copy));
    CHECK_EQUAL(copyFromUser(copy, 0xffff800000000000, sizeof(copy)), sizeof(copy));
    for (size_t index = 0; index < sizeof(copy); index++) {
        CHECK_EQUAL(copy[index], '\0');
    }
}

// The copy's assembly returns RCX's count of bytes left, 0 here; the bytes beyond size untouched.
TEST(theCopyMovesExactlySizeBytes) {
    char source[64];
    char copy[64];
    for (size_t index = 0; index < sizeof(source); index++) {
        source[index] = (char)index;
    }
    memset(copy, 'x', sizeof(copy));
    CHECK_EQUAL(copyUserGeneric(copy, source, 40), (size_t)0);
    CHECK(memcmp(copy, source, 40) == 0);
    CHECK_EQUAL(copy[40], 'x');
    CHECK_EQUAL(copy[63], 'x');
}
