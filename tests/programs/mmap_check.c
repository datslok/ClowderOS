// A static Linux program mapping anonymous memory with mmap(2) and giving it back with munmap(2), built by Clang
// without a libc (the Makefile's programs; tests/programs/start.S). Each answer is checked against Linux's: where
// mappings go, a MAP_FIXED replacing what was there, the refusals and their error codes, the overcommit guess. A failed
// check ends it by exit_group with the check's number; once all passed it says so and reads a page it unmapped, and
// the kernel ends it by SIGSEGV, its exit status 11.
#include "syscalls.h"

#include <stddef.h>
#include <stdint.h>

static constexpr uint64_t PAGE = 4096;
static constexpr uint64_t GIB = 1ull << 30;
static constexpr uint64_t TIB = 1ull << 40;

// Linux's values (include/uapi/asm-generic/mman-common.h, mman.h, arch/x86/include/uapi/asm/mman.h).
static constexpr uint64_t PROT_READ = 0x1;
static constexpr uint64_t PROT_WRITE = 0x2;
static constexpr uint64_t MAP_PRIVATE = 0x02;
static constexpr uint64_t MAP_FIXED = 0x10;
static constexpr uint64_t MAP_ANONYMOUS = 0x20;
static constexpr uint64_t MAP_32BIT = 0x40;
static constexpr uint64_t MAP_NORESERVE = 0x4000;
static constexpr uint64_t MAP_POPULATE = 0x8000;
static constexpr uint64_t MAP_FIXED_NOREPLACE = 0x100000;

static constexpr long EBADF = 9;
static constexpr long ENOMEM = 12;
static constexpr long EEXIST = 17;
static constexpr long EINVAL = 22;

static constexpr uint64_t READ_WRITE = PROT_READ | PROT_WRITE;
static constexpr uint64_t PRIVATE = MAP_PRIVATE | MAP_ANONYMOUS;
// A hint far from anything the loader placed: 8 GiB.
static constexpr uint64_t HINT = 8 * GIB;

static const char PASSED[] = "mmap_check: mappings placed, replaced, refused and unmapped as Linux's\n";

// fd -1, as the man page asks of anonymous memory; offset 0.
static long mapCall(uint64_t address, uint64_t length, uint64_t prot, uint64_t flags) {
    return linuxCall6(SYS_mmap, address, length, prot, flags, UINT64_MAX, 0);
}

static long unmapCall(uint64_t address, uint64_t length) {
    return linuxCall3(SYS_munmap, address, length, 0);
}

static volatile unsigned char *bytesAt(long address) {
    return (volatile unsigned char *)(uintptr_t)address;
}

// Top-down below the stack: a second mapping just under the first. New memory reads zero and keeps what is written;
// then a hint taken as given.
static int checkPlaced(uint64_t stack, long *first) {
    long mapped = mapCall(0, 3 * PAGE, READ_WRITE, PRIVATE);
    if (mapped <= 0 || mapped % PAGE != 0 || (uint64_t)mapped + 3 * PAGE > stack) {
        return 1;
    }
    if (mapCall(0, PAGE, READ_WRITE, PRIVATE) != mapped - (long)PAGE) {
        return 2;
    }
    volatile unsigned char *bytes = bytesAt(mapped);
    if (bytes[0] != 0 || bytes[3 * PAGE - 1] != 0) {
        return 3;
    }
    bytes[0] = 1;
    bytes[PAGE] = 2;
    bytes[3 * PAGE - 1] = 3;
    if (bytes[0] != 1 || bytes[PAGE] != 2 || bytes[3 * PAGE - 1] != 3) {
        return 4;
    }
    if (mapCall(HINT, PAGE, READ_WRITE, PRIVATE) != (long)HINT) {
        return 5;
    }
    *first = mapped;
    return 0;
}

// MAP_FIXED over the middle page: a new zeroed page there, its neighbours kept; MAP_FIXED_NOREPLACE refused.
static int checkFixed(long first) {
    volatile unsigned char *bytes = bytesAt(first);
    if (mapCall((uint64_t)first + PAGE, PAGE, PROT_READ, PRIVATE | MAP_FIXED) != first + (long)PAGE) {
        return 6;
    }
    if (bytes[PAGE] != 0) {
        return 7;
    }
    if (bytes[0] != 1 || bytes[3 * PAGE - 1] != 3) {
        return 8;
    }
    if (mapCall((uint64_t)first - PAGE, PAGE, READ_WRITE, PRIVATE | MAP_FIXED_NOREPLACE) != -EEXIST) {
        return 9;
    }
    return 0;
}

static int checkRefusals(long first) {
    if (mapCall(0, 0, READ_WRITE, PRIVATE) != -EINVAL) {
        return 10;
    }
    // A file mapping with fd -1: no such file.
    if (mapCall(0, PAGE, READ_WRITE, MAP_PRIVATE) != -EBADF) {
        return 11;
    }
    if (mapCall(HINT + 1, PAGE, READ_WRITE, PRIVATE | MAP_FIXED) != -EINVAL) {
        return 12;
    }
    if (unmapCall((uint64_t)first + 1, PAGE) != -EINVAL || unmapCall((uint64_t)first, 0) != -EINVAL) {
        return 13;
    }
    return 0;
}

// MAP_32BIT between 1 and 2 GiB; 1 TiB, more than the machine's RAM, refused unless MAP_NORESERVE, then only its
// touched pages used; MAP_POPULATE's pages zero.
static int checkLarge(void) {
    long low = mapCall(0, PAGE, READ_WRITE, PRIVATE | MAP_32BIT);
    if (low < (long)GIB || low + (long)PAGE > (long)(2 * GIB)) {
        return 14;
    }
    if (mapCall(0, TIB, READ_WRITE, PRIVATE) != -ENOMEM) {
        return 15;
    }
    long large = mapCall(0, TIB, READ_WRITE, PRIVATE | MAP_NORESERVE);
    if (large <= 0) {
        return 16;
    }
    volatile unsigned char *bytes = bytesAt(large);
    bytes[0] = 4;
    bytes[TIB - 1] = 5;
    if (bytes[0] != 4 || bytes[TIB - 1] != 5 || bytes[TIB / 2] != 0) {
        return 17;
    }
    if (unmapCall((uint64_t)large, TIB) != 0) {
        return 18;
    }
    long populated = mapCall(0, 4 * PAGE, READ_WRITE, PRIVATE | MAP_POPULATE);
    if (populated <= 0 || bytesAt(populated)[0] != 0 || bytesAt(populated)[4 * PAGE - 1] != 0) {
        return 19;
    }
    return 0;
}

int programCheck(uint64_t *stack, uint64_t registers, uint64_t flags) {
    (void)registers;
    (void)flags;
    long first = 0;
    int failed = checkPlaced((uint64_t)(uintptr_t)stack, &first);
    if (failed == 0) {
        failed = checkFixed(first);
    }
    if (failed == 0) {
        failed = checkRefusals(first);
    }
    if (failed == 0) {
        failed = checkLarge();
    }
    if (failed == 0 && unmapCall((uint64_t)first, 3 * PAGE) != 0) {
        failed = 20;
    }
    if (failed != 0) {
        return failed;
    }
    linuxWrite(1, (uint64_t)(uintptr_t)PASSED, sizeof PASSED - 1);
    return 100 + bytesAt(first)[0];
}
