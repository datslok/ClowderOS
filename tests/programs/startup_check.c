// A static Linux program making the calls musl and glibc make as they start and print, built by Clang without a libc
// (the Makefile's programs; tests/programs/start.S): writev(2), getrandom(2), set_robust_list(2) and the process's
// IDs, each answer checked against Linux's, above all where a page is missing, which the Windows tests cannot show. The
// exit code is the number of the first check that failed, 0 when all passed.
#include "syscalls.h"

#include <stddef.h>
#include <stdint.h>

static constexpr long EBADF = 9;
static constexpr long EFAULT = 14;
static constexpr long EINVAL = 22;

static constexpr size_t PAGE = 4096;
static constexpr uint64_t UNMAPPED = 0x10000;
static constexpr uint64_t SEGMENTS_MAX = 1024;

struct Segment {
    uint64_t base;
    uint64_t length;
};

static const char PASSED[] = "startup_check: writev, getrandom, set_robust_list and IDs as Linux's\n";
static constexpr size_t PASSED_LENGTH = sizeof PASSED - 1;

// Two pages, the second unmapped by the check.
static alignas(4096) unsigned char pages[2 * PAGE];
static struct Segment segments[SEGMENTS_MAX + 1];

static uint64_t address(const void *data) {
    return (uint64_t)(uintptr_t)data;
}

static long writev(uint64_t fd, const struct Segment *from, uint64_t count) {
    return linuxCall3(SYS_writev, fd, address(from), count);
}

static long getrandom(uint64_t to, uint64_t size, uint64_t flags) {
    return linuxCall3(SYS_getrandom, to, size, flags);
}

static int checkWritevRefused(void) {
    // A fault in the first 2048 bytes writes nothing, the good segment before it included.
    const struct Segment secondMissing[] = {{.base = address("lost\n"), .length = 5}, {.base = UNMAPPED, .length = 1}};
    if (writev(1, secondMissing, 2) != -EFAULT) {
        return 1;
    }
    // Segments running into a missing page: the length read before it, too long, is answered first.
    struct Segment *last = (struct Segment *)&pages[PAGE] - 1;
    *last = (struct Segment){.base = address(PASSED), .length = 1};
    if (writev(1, last, 2) != -EFAULT) {
        return 2;
    }
    last->length = UINT64_MAX;
    if (writev(1, last, 2) != -EINVAL) {
        return 3;
    }
    return writev(3, segments, 1) != -EBADF || writev(1, segments, SEGMENTS_MAX + 1) != -EINVAL ? 4 : 0;
}

static int checkRandom(void) {
    // 100 bytes before the missing page: a whole block, then what fits of the next.
    if (getrandom(address(&pages[PAGE - 100]), 200, 0) != 100) {
        return 5;
    }
    if (getrandom(address(&pages[PAGE - 8]), 32, 0) != 8 || getrandom(UNMAPPED, 16, 0) != -EFAULT) {
        return 6;
    }
    // Two draws the same would be a 1 in 2^128 chance.
    uint64_t first[2] = {};
    uint64_t second[2] = {};
    if (getrandom(address(first), sizeof first, 1) != 16 || getrandom(address(second), sizeof second, 1) != 16) {
        return 7;
    }
    return first[0] == second[0] && first[1] == second[1] ? 8 : 0;
}

// A process's first thread has its process's ID; no process started this one. The address is kept unread, so a bad
// one is fine.
static int checkIds(void) {
    long id = linuxCall3(SYS_getpid, 0, 0, 0);
    if (id < 1 || linuxCall3(SYS_gettid, 0, 0, 0) != id) {
        return 12;
    }
    if (linuxCall3(SYS_set_tid_address, UNMAPPED, 0, 0) != id || linuxCall3(SYS_getpid, 0, 0, 0) != id) {
        return 13;
    }
    return linuxCall3(SYS_getppid, 0, 0, 0) != 0 ? 14 : 0;
}

// The line in as many segments as a call may name, one byte each and the rest empty.
static int writeLine(void) {
    for (size_t index = 0; index < SEGMENTS_MAX; index++) {
        segments[index] = (struct Segment){.base = address(PASSED) + index, .length = index < PASSED_LENGTH};
    }
    return writev(1, segments, SEGMENTS_MAX) != (long)PASSED_LENGTH ? 11 : 0;
}

int programCheck(uint64_t *stack, uint64_t registers, uint64_t flags) {
    (void)stack;
    (void)registers;
    (void)flags;
    if (linuxCall3(SYS_munmap, address(&pages[PAGE]), PAGE, 0) != 0) {
        return 9;
    }
    int failed = checkWritevRefused();
    if (failed == 0) {
        failed = checkRandom();
    }
    if (failed == 0) {
        failed = checkIds();
    }
    if (failed != 0) {
        return failed;
    }
    if (linuxCall3(SYS_set_robust_list, address(segments), 24, 0) != 0 ||
        linuxCall3(SYS_set_robust_list, address(segments), 23, 0) != -EINVAL) {
        return 10;
    }
    return writeLine();
}
