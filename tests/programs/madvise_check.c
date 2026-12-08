// A static Linux program advising the kernel on its memory by madvise(2), built by Clang without a libc (the Makefile's
// programs; tests/programs/start.S). Each answer is checked against Linux's: the refusals, pages dropped and zero
// again, shared memory kept, holes skipped, pages mapped ahead, advice kept on a region. A failed check ends it by
// exit_group with the check's number; once all passed it says so and ends with 0.
#include "syscalls.h"

#include <stdint.h>

static constexpr uint64_t PAGE = 4096;

// Linux's values (include/uapi/asm-generic/mman-common.h, mman.h).
static constexpr uint64_t PROT_READ = 0x1;
static constexpr uint64_t PROT_WRITE = 0x2;
static constexpr uint64_t MAP_SHARED = 0x01;
static constexpr uint64_t MAP_PRIVATE = 0x02;
static constexpr uint64_t MAP_ANONYMOUS = 0x20;
static constexpr uint64_t MADV_DONTNEED = 4;
static constexpr uint64_t MADV_FREE = 8;
static constexpr uint64_t MADV_REMOVE = 9;
static constexpr uint64_t MADV_DONTFORK = 10;
static constexpr uint64_t MADV_HUGEPAGE = 14;
static constexpr uint64_t MADV_POPULATE_READ = 22;
static constexpr uint64_t MADV_POPULATE_WRITE = 23;
static constexpr long ENOMEM = 12;
static constexpr long EINVAL = 22;

// More pages than are flushed one at a time (33), and than one batch of freed pages holds (512).
static constexpr uint64_t MANY = 600;

static const char PASSED[] = "madvise_check: pages dropped, kept and mapped ahead as Linux's\n";

static long map(uint64_t length, uint64_t prot, uint64_t type) {
    return linuxCall6(SYS_mmap, 0, length, prot, type | MAP_ANONYMOUS, UINT64_MAX, 0);
}

static long advise(uint64_t address, uint64_t length, uint64_t advice) {
    return linuxCall3(SYS_madvise, address, length, advice);
}

static volatile unsigned char *bytesAt(uint64_t address) {
    return (volatile unsigned char *)(uintptr_t)address;
}

// The advice is an int: the register's upper half is ignored.
static int checkRefused(uint64_t start) {
    if (advise(start + 1, PAGE, MADV_DONTNEED) != -EINVAL || advise(start, PAGE, MADV_HUGEPAGE) != -EINVAL) {
        return 1;
    }
    if (advise(start, 0, MADV_DONTNEED) != 0 || advise(PAGE, PAGE, MADV_DONTNEED) != -ENOMEM) {
        return 2;
    }
    return advise(start, PAGE, 1ull << 32 | MADV_DONTFORK) != 0 ? 3 : 0;
}

// Each drop follows a write, so the TLB holds the page: without a flush the old byte would still be read.
static int checkDropped(uint64_t start) {
    bytesAt(start)[0] = 1;
    bytesAt(start + PAGE)[0] = 2;
    if (advise(start, PAGE, MADV_DONTNEED) != 0 || bytesAt(start)[0] != 0 || bytesAt(start + PAGE)[0] != 2) {
        return 4;
    }
    bytesAt(start)[0] = 3;
    if (bytesAt(start)[0] != 3 || advise(start + PAGE, PAGE, MADV_FREE) != 0) {
        return 5;
    }
    // Linux may keep a freed page's byte until memory runs short; the next write stays in any case.
    bytesAt(start + PAGE)[0] = 4;
    return bytesAt(start + PAGE)[0] != 4 ? 6 : 0;
}

static int checkManyDropped(void) {
    long mapped = map(MANY * PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE);
    if (mapped <= 0) {
        return 7;
    }
    uint64_t start = (uint64_t)mapped;
    for (uint64_t page = 0; page < MANY; page++) {
        bytesAt(start + page * PAGE)[0] = 5;
    }
    if (advise(start, MANY * PAGE, MADV_DONTNEED) != 0) {
        return 8;
    }
    for (uint64_t page = 0; page < MANY; page++) {
        if (bytesAt(start + page * PAGE)[0] != 0) {
            return 9;
        }
    }
    return 0;
}

static int checkShared(void) {
    long mapped = map(PAGE, PROT_READ | PROT_WRITE, MAP_SHARED);
    if (mapped <= 0) {
        return 10;
    }
    uint64_t start = (uint64_t)mapped;
    bytesAt(start)[0] = 6;
    if (advise(start, PAGE, MADV_DONTNEED) != 0 || bytesAt(start)[0] != 6) {
        return 11;
    }
    return advise(start, PAGE, MADV_REMOVE) != 0 || bytesAt(start)[0] != 0 ? 12 : 0;
}

// The middle page of three unmapped: those either side are dropped, the hole answered.
static int checkHole(uint64_t start) {
    bytesAt(start)[0] = 7;
    bytesAt(start + 2 * PAGE)[0] = 7;
    if (linuxCall3(SYS_munmap, start + PAGE, PAGE, 0) != 0 || advise(start, 3 * PAGE, MADV_DONTNEED) != -ENOMEM) {
        return 13;
    }
    return bytesAt(start)[0] != 0 || bytesAt(start + 2 * PAGE)[0] != 0 ? 14 : 0;
}

static int checkPopulated(void) {
    long mapped = map(2 * PAGE, PROT_READ, MAP_PRIVATE);
    if (mapped <= 0) {
        return 15;
    }
    uint64_t start = (uint64_t)mapped;
    if (advise(start, 2 * PAGE, MADV_POPULATE_WRITE) != -EINVAL || advise(start, 2 * PAGE, MADV_POPULATE_READ) != 0) {
        return 16;
    }
    if (linuxCall3(SYS_mprotect, start, 2 * PAGE, PROT_READ | PROT_WRITE) != 0 ||
        advise(start, 2 * PAGE, MADV_POPULATE_WRITE) != 0) {
        return 17;
    }
    bytesAt(start)[0] = 8;
    return bytesAt(start)[0] != 8 || bytesAt(start + PAGE)[0] != 0 ? 18 : 0;
}

int programCheck(uint64_t *stack, uint64_t registers, uint64_t flags) {
    (void)stack;
    (void)registers;
    (void)flags;
    long mapped = map(3 * PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE);
    if (mapped <= 0) {
        return 19;
    }
    uint64_t start = (uint64_t)mapped;
    int failed = checkRefused(start);
    if (failed == 0) {
        failed = checkDropped(start);
    }
    if (failed == 0) {
        failed = checkManyDropped();
    }
    if (failed == 0) {
        failed = checkShared();
    }
    if (failed == 0) {
        failed = checkHole(start);
    }
    if (failed == 0) {
        failed = checkPopulated();
    }
    if (failed == 0) {
        linuxWrite(1, (uint64_t)(uintptr_t)PASSED, sizeof PASSED - 1);
    }
    return failed;
}
