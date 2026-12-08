// arch_prctl(2) (syscall/arch_prctl.h) against Linux v6.12's do_arch_prctl_64, on fake bases, and copy_to_user, which
// its gets use. Windows' own addresses lie below 2^47, so they stand in for user memory. The CPU's registers are the
// boot tests' (init/user_tests.c).
#include "syscall/arch_prctl.h"

#include "arch/user_access.h"
#include "lib/errno.h"
#include "syscall/handlers.h"
#include "test.h"

#include <string.h>

static uint64_t bases[2];
static unsigned baseWrites;

static uint64_t readBase(enum UserBase base) {
    return bases[base];
}

static void writeBase(enum UserBase base, uint64_t value) {
    bases[base] = value;
    baseWrites++;
}

static const struct UserBaseAccess FAKE = {.read = readBase, .write = writeBase};

static int64_t call(int option, uint64_t argument) {
    return archPrctl(&FAKE, option, argument);
}

static void startBases(void) {
    bases[USER_BASE_FS] = 0x1000;
    bases[USER_BASE_GS] = 0x2000;
    baseWrites = 0;
}

// The numbers of arch/x86/include/uapi/asm/prctl.h.
TEST(archPrctlsOptionsAreLinuxs) {
    CHECK_EQUAL(ARCH_SET_GS, 0x1001);
    CHECK_EQUAL(ARCH_SET_FS, 0x1002);
    CHECK_EQUAL(ARCH_GET_FS, 0x1003);
    CHECK_EQUAL(ARCH_GET_GS, 0x1004);
    CHECK_EQUAL(syscallHandlers[SYS_arch_prctl], sysArchPrctl);
}

TEST(archPrctlSetsEachBaseAlone) {
    startBases();
    CHECK_EQUAL(call(ARCH_SET_FS, 0x7f0000001740), 0);
    CHECK_EQUAL(bases[USER_BASE_FS], 0x7f0000001740ull);
    CHECK_EQUAL(bases[USER_BASE_GS], 0x2000ull);
    CHECK_EQUAL(call(ARCH_SET_GS, 0), 0);
    CHECK_EQUAL(bases[USER_BASE_FS], 0x7f0000001740ull);
    CHECK_EQUAL(bases[USER_BASE_GS], 0ull);
}

// TASK_SIZE_MAX, 2^47 - 4096, is the first address refused: -EPERM, not -EINVAL, and nothing written.
TEST(archPrctlRefusesABasePastUserSpace) {
    startBases();
    CHECK_EQUAL(call(ARCH_SET_FS, 0x7fffffffefff), 0);
    CHECK_EQUAL(call(ARCH_SET_GS, 0x7fffffffefff), 0);
    CHECK_EQUAL(baseWrites, 2u);
    CHECK_EQUAL(call(ARCH_SET_FS, 0x7ffffffff000), (int64_t)-EPERM);
    CHECK_EQUAL(call(ARCH_SET_GS, 0x7ffffffff000), (int64_t)-EPERM);
    CHECK_EQUAL(call(ARCH_SET_GS, 0xffff800000000000), (int64_t)-EPERM);
    CHECK_EQUAL(baseWrites, 2u);
}

TEST(archPrctlGetsABaseIntoUserMemory) {
    startBases();
    uint64_t got = 0;
    CHECK_EQUAL(call(ARCH_GET_FS, (uint64_t)(uintptr_t)&got), 0);
    CHECK_EQUAL(got, 0x1000ull);
    CHECK_EQUAL(call(ARCH_GET_GS, (uint64_t)(uintptr_t)&got), 0);
    CHECK_EQUAL(got, 0x2000ull);
    CHECK_EQUAL(call(ARCH_GET_FS, 0xffff800000000000), (int64_t)-EFAULT);
    CHECK_EQUAL(call(ARCH_GET_GS, 0xffff800000000000), (int64_t)-EFAULT);
    CHECK_EQUAL(baseWrites, 0u);
}

// 0x1005 is past the four; 0x3001 was never in Linux's released headers (an early ARCH_CET_STATUS).
TEST(archPrctlRefusesOtherOptions) {
    startBases();
    CHECK_EQUAL(call(0, 0), (int64_t)-EINVAL);
    CHECK_EQUAL(call(0x1005, 0), (int64_t)-EINVAL);
    CHECK_EQUAL(call(0x3001, 0), (int64_t)-EINVAL);
    CHECK_EQUAL(baseWrites, 0u);
}

TEST(aCopyToUserMovesExactlySizeBytes) {
    char copy[16];
    memset(copy, 'x', sizeof(copy));
    CHECK_EQUAL(copyToUser((uint64_t)(uintptr_t)copy, "Hello, world!", 5), (size_t)0);
    CHECK(memcmp(copy, "Hellox", 6) == 0);
}

// A range past user space's end, inside the test's own memory so a write would show, and a kernel address.
TEST(aCopyToARefusedRangeWritesNothing) {
    char copy[16];
    memset(copy, 'x', sizeof(copy));
    CHECK_EQUAL(copyToUser((uint64_t)(uintptr_t)copy, "Hello", UINT64_MAX), (size_t)UINT64_MAX);
    CHECK_EQUAL(copy[0], 'x');
    CHECK_EQUAL(copyToUser(0xffff800000000000, "Hello", 5), (size_t)5);
}
