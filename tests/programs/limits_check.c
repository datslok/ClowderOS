// A static Linux program changing its own limits by prlimit64(2), getrlimit(2) and setrlimit(2), built by Clang without
// a libc (the Makefile's programs; tests/programs/start.S): each answer checked against Linux's, then what RLIMIT_AS,
// RLIMIT_DATA and RLIMIT_STACK refuse. A failed check ends it by exit_group with the check's number; once all passed it
// says so, lowers its stack limit below what it needs next and dies of SIGSEGV.
#include "syscalls.h"

#include <stddef.h>
#include <stdint.h>

static constexpr uint64_t RLIMIT_DATA = 2;
static constexpr uint64_t RLIMIT_STACK = 3;
static constexpr uint64_t RLIMIT_AS = 9;
static constexpr long ESRCH = 3;
static constexpr long ENOMEM = 12;
static constexpr long EFAULT = 14;
static constexpr long EINVAL = 22;

static constexpr uint64_t MIB = 1024 * 1024;
static constexpr uint64_t PAGE = 4096;
static constexpr uint64_t UNMAPPED = 0x10000;
static constexpr uint64_t PROT_READ = 1;
static constexpr uint64_t READ_WRITE = 3;
static constexpr uint64_t PRIVATE_ANONYMOUS = 0x22;

struct Limit {
    uint64_t soft;
    uint64_t hard;
};

static const char PASSED[] = "limits_check: limits read, set and kept to as Linux's, 12 MiB of stack among them\n";

static uint64_t address(const void *data) {
    return (uint64_t)(uintptr_t)data;
}

static long prlimit(uint64_t id, uint64_t resource, uint64_t new, uint64_t old) {
    return linuxCall6(SYS_prlimit64, id, resource, new, old, 0, 0);
}

static long setSoft(uint64_t resource, uint64_t soft) {
    const struct Limit limit = {.soft = soft, .hard = UINT64_MAX};
    return linuxCall3(SYS_setrlimit, resource, address(&limit), 0);
}

static long map(uint64_t length, uint64_t prot) {
    return linuxCall6(SYS_mmap, 0, length, prot, PRIVATE_ANONYMOUS, UINT64_MAX, 0);
}

// Its own by 0 and by its ID, a kernel thread's, nobody's; addresses with no page.
static int checkCalls(void) {
    struct Limit limit = {};
    uint64_t id = (uint64_t)linuxCall3(SYS_getpid, 0, 0, 0);
    if (linuxCall3(SYS_getrlimit, RLIMIT_STACK, address(&limit), 0) != 0 || limit.soft != 8 * MIB ||
        limit.hard != UINT64_MAX) {
        return 1;
    }
    const struct Limit new = {.soft = 9 * MIB, .hard = UINT64_MAX};
    if (prlimit(id, RLIMIT_STACK, address(&new), address(&limit)) != 0 || limit.soft != 8 * MIB ||
        prlimit(0, RLIMIT_STACK, 0, address(&limit)) != 0 || limit.soft != 9 * MIB) {
        return 2;
    }
    if (prlimit(1, RLIMIT_STACK, 0, address(&limit)) != 0 && prlimit(1, RLIMIT_STACK, 0, 0) != -ESRCH) {
        return 3;
    }
    if (prlimit(id + 1000, RLIMIT_STACK, 0, 0) != -ESRCH || prlimit(0, 16, 0, 0) != -EINVAL) {
        return 4;
    }
    return prlimit(0, RLIMIT_STACK, UNMAPPED, 0) != -EFAULT || prlimit(0, RLIMIT_STACK, 0, UNMAPPED) != -EFAULT ? 5 : 0;
}

// The program itself is far below 64 MiB.
static int checkMemory(void) {
    if (setSoft(RLIMIT_AS, 64 * MIB) != 0 || map(64 * MIB, PROT_READ) != -ENOMEM || map(MIB, PROT_READ) < 0) {
        return 6;
    }
    if (setSoft(RLIMIT_AS, UINT64_MAX) != 0 || map(64 * MIB, PROT_READ) < 0) {
        return 7;
    }
    uint64_t heap = (uint64_t)linuxCall3(SYS_brk, 0, 0, 0);
    if (setSoft(RLIMIT_DATA, 4 * MIB) != 0 || map(5 * MIB, READ_WRITE) != -ENOMEM || map(4 * MIB, PROT_READ) < 0 ||
        map(MIB, READ_WRITE) < 0 || (uint64_t)linuxCall3(SYS_brk, heap + 4 * MIB, 0, 0) != heap) {
        return 8;
    }
    return setSoft(RLIMIT_DATA, UINT64_MAX) != 0 ? 9 : 0;
}

// The whole array kept: Clang cuts one down to the bytes used while nothing else could see the rest.
static void keepWhole(volatile unsigned char *array) {
    __asm__ volatile("" : : "r"(array) : "memory");
}

// 12 MiB in one frame, its lowest byte touched first.
[[gnu::noinline]] static int useStack(void) {
    volatile unsigned char array[12 * MIB];
    keepWhole(array);
    array[0] = 1;
    array[sizeof array - PAGE] = 2;
    return array[0] + array[sizeof array - PAGE] + array[6 * MIB];
}

[[gnu::noinline]] static int useMoreStack(void) {
    volatile unsigned char array[14 * MIB];
    keepWhole(array);
    array[0] = 1;
    return array[0];
}

int programCheck(uint64_t *stack, uint64_t registers, uint64_t flags) {
    (void)stack;
    (void)registers;
    (void)flags;
    int failed = checkCalls();
    if (failed == 0) {
        failed = checkMemory();
    }
    if (failed != 0) {
        return failed;
    }
    if (setSoft(RLIMIT_STACK, 16 * MIB) != 0 || (useStack() & 3) != 3) {
        return 10;
    }
    linuxWrite(1, address(PASSED), sizeof PASSED - 1);
    if (setSoft(RLIMIT_STACK, 13 * MIB) != 0) {
        return 11;
    }
    return 100 + useMoreStack();
}
